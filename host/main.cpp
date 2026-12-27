// bitfall: command-line front end.
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include "campaign.h"
#include "disasm.h"
#include "firmware_images.h"

using namespace bf;

namespace {

const char* const USAGE = R"(bitfall - radiation fault-injection lab for a RISC-V flight computer

usage: bitfall <command> [options]

  fly        fly one mission and print the outcome
               --config C --seed N --trace (1 Hz telemetry) --events
  inject     fly one mission with a single upset
               --config C --seed N --target T --bit N --at SECONDS [--double]
  campaign   statistical single-upset campaign; prints a table
               --config all|C[,C...] --n N --seed N --missions N --double
               --threads N --json FILE --csv FILE (one line per injected fault)
  storm      missions under continuous bombardment
               --config all|C[,C...] --flux F[,F...] (upsets per Mbit per second)
               --runs N --seed N --mbu FRACTION --threads N --json FILE
  hotspots   rank firmware variables by how often a flipped bit in them loses the vehicle
               --config C --n N --seed N --json FILE
  bench      measure simulator and campaign-engine speed
  disasm     print the firmware listing: --config C
  profiles   list the named protection profiles

configs: a profile name, or flags joined with '+': ecc wdt isolate lockstep shadow none
targets: ram ecc-bits regfile pipeline csr pc devices
)";

[[noreturn]] void fail(const std::string& why) { throw std::invalid_argument(why); }

class Args {
 public:
  Args(int argc, char** argv, const std::map<std::string, bool>& spec) {
    for (int i = 2; i < argc; i++) {
      const std::string name = argv[i];
      const auto it = spec.find(name);
      if (it == spec.end()) fail("unknown option '" + name + "' for '" + argv[1] + "'");
      if (!it->second) { values_[name] = ""; continue; }
      if (++i >= argc) fail("option " + name + " needs a value");
      values_[name] = argv[i];
    }
  }
  bool has(const std::string& n) const { return values_.count(n) != 0; }
  std::string str(const std::string& n, const std::string& d) const { return has(n) ? values_.at(n) : d; }
  template <class T>
  T num(const std::string& n, T d, T lo, T hi) const {
    if (!has(n)) return d;
    return parse<T>(values_.at(n), n, lo, hi);
  }
  template <class T>
  static T parse(const std::string& s, const std::string& what, T lo, T hi) {
    T v{};
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc() || end != s.data() + s.size() || !(v >= lo && v <= hi))
      fail(what + ": '" + s + "' is not a number in the accepted range");
    return v;
  }

 private:
  std::map<std::string, std::string> values_;
};

u32 config_arg(const std::string& s) {
  u32 cfg;
  if (!parse_config(s, cfg)) fail("unknown config '" + s + "' (try 'bitfall profiles')");
  return cfg;
}

std::vector<std::string> split(const std::string& s) {
  std::vector<std::string> out;
  for (size_t at = 0; at <= s.size();) {
    const size_t c = std::min(s.find(',', at), s.size());
    out.push_back(s.substr(at, c - at));
    at = c + 1;
  }
  return out;
}

std::vector<std::string> config_list(const std::string& s) {
  if (s != "all") return split(s);
  std::vector<std::string> out;
  for (const Profile& p : PROFILES) out.push_back(p.name);
  return out;
}

std::ofstream open_out(const std::string& path) {
  std::ofstream f(path);
  if (!f) fail("cannot write to '" + path + "'");
  return f;
}

std::string symbolize(const FirmwareImage& fw, u32 addr) {
  if (addr - ROM_BASE >= ROM_SIZE && addr - RAM_BASE >= RAM_SIZE) return "an address outside flash and SRAM";
  const Symbol* best = nullptr;
  for (u32 i = 0; i < fw.symbol_count; i++)
    if (fw.symbols[i].addr <= addr && (addr < ROM_BASE + ROM_SIZE) == (fw.symbols[i].addr < ROM_BASE + ROM_SIZE)) best = &fw.symbols[i];
  if (!best) return "?";
  if (addr >= RAM_BASE && best->size && addr >= best->addr + best->size) {
    if (addr >= 0x20800 && addr < 0x20c00) return "kernel stack";
    if (addr >= 0x21000 && addr < 0x21800) return "nav stack";
    if (addr >= 0x21800 && addr < 0x22000) return "gnc stack";
    if (addr >= 0x22000) return "tlm stack";
    return "unused";
  }
  return best->name;
}

const char* flight_name(Flight f) {
  static const char* const n[] = {"flying", "LANDED", "CRASHED", "TIMEOUT"};
  return n[(u32)f];
}

void print_events(const Machine& m, const FirmwareImage& fw) {
  static const char* const names[] = {"", "inject", "ecc corrected", "ecc uncorrectable", "trap", "shadow mismatch",
                                      "watchdog reset", "lockstep reset", "task restart", "kernel panic", "boot", "touchdown"};
  std::vector<Event> all;
  const auto collect = [&all](const Event* ring, u32 size, u32 total) {
    for (u32 i = total > size ? total - size : 0; i < total; i++) all.push_back(ring[i % size]);
  };
  collect(m.st.minor, MINOR_RING, m.st.minor_count);
  collect(m.st.ev, EVENT_RING, m.st.ev_count);
  std::stable_sort(all.begin(), all.end(), [](const Event& a, const Event& b) { return a.cycle < b.cycle; });
  for (const Event& e : all) {
    std::printf("  %9.6fs  %-18s", (double)e.cycle / CLOCK_HZ, names[(u32)e.kind]);
    if (e.kind == Ev::Trap) std::printf(" cause %u, value %08x, in %s", e.info, e.info2, symbolize(fw, e.pc).c_str());
    else if (e.kind == Ev::ShadowMismatch || e.kind == Ev::WatchdogReset || e.kind == Ev::LockstepReset)
      std::printf(" in %s", symbolize(fw, e.pc).c_str());
    else if (e.kind == Ev::EccCorrected || e.kind == Ev::EccUncorrectable)
      std::printf(" %08x (%s)", e.info, symbolize(fw, e.info).c_str());
    else if (e.kind == Ev::Inject) std::printf(" %s bit %u", target_name((Target)e.info), e.info2);
    else if (e.kind == Ev::TaskRestart) std::printf(" task %u", e.info);
    std::printf("\n");
  }
}

int report_flight(const Machine& m, const FirmwareImage& fw, bool events) {
  const Plant& p = m.plant;
  if (events) print_events(m, fw);
  std::printf("%s after %.2f s: x %+.2f m, vx %+.2f m/s, vy %+.2f m/s, tilt %+.1f deg, fuel %.1f kg\n", flight_name(p.flight),
              (double)m.cycle / CLOCK_HZ, p.x, p.vx, p.vy, p.th * 180 / PI, p.fuel);
  std::printf("cpu load %.1f%%, ipc %.2f, traps %u, shadow hits %u, ecc fixes %u, task restarts %u, resets %u\n",
              100.0 * (double)m.st.active_cycles / (double)m.cycle, (double)m.st.instret / (double)m.st.active_cycles, m.st.traps,
              m.st.shadow_hits, m.st.ecc_corrected, m.st.task_restarts, m.st.boots - 1);
  std::printf("state hash %016llx\n", (unsigned long long)machine_hash(m));
  return p.flight == Flight::Landed ? 0 : 3;
}

int cmd_fly(const Args& a) {
  const u32 cfg = config_arg(a.str("--config", "hardened"));
  const FirmwareImage& fw = firmware_for(cfg);
  auto m = std::make_unique<Machine>();
  machine_init(*m, cfg, a.num<u64>("--seed", 1, 0, ~0ull));
  while (!m->done) {
    machine_run(*m, fw.rom, a.has("--trace") ? m->cycle + CLOCK_HZ : ~0ull);
    const Plant& p = m->plant;
    if (a.has("--trace"))
      std::printf("t %5.1f  x %7.1f  y %6.1f  vx %6.2f  vy %6.2f  tilt %6.1f  throttle %.2f\n", (double)m->cycle / CLOCK_HZ, p.x, p.y,
                  p.vx, p.vy, p.th * 180 / PI, p.throttle);
  }
  return report_flight(*m, fw, a.has("--events"));
}

int cmd_inject(const Args& a) {
  const u32 cfg = config_arg(a.str("--config", "bare"));
  const std::string name = a.str("--target", "regfile");
  u32 t = 0;
  while (t < TARGET_COUNT && name != target_name((Target)t)) t++;
  if (t == TARGET_COUNT) fail("unknown target '" + name + "'");
  const u32 bits = target_bits((Target)t, cfg);
  if (!bits) fail("target '" + name + "' does not exist in config " + config_string(cfg));
  const u32 bit = a.num<u32>("--bit", 0, 0, bits - 1);
  const double at = a.num<double>("--at", 10.0, 0.0, (double)MISSION_TIMEOUT_S);

  const FirmwareImage& fw = firmware_for(cfg);
  auto m = std::make_unique<Machine>();
  machine_init(*m, cfg, a.num<u64>("--seed", 1, 0, ~0ull));
  machine_run(*m, fw.rom, (u64)(at * CLOCK_HZ));
  if (m->done) fail("the mission is already over at that time");
  inject(*m, (Target)t, bit);
  if (a.has("--double")) flip(*m, (Target)t, neighbour_bit((Target)t, bit));
  machine_run(*m, fw.rom, ~0ull);
  return report_flight(*m, fw, true);
}

std::string json_report(const CampaignReport& r) {
  char b[512];
  std::snprintf(b, sizeof b,
                "{\"name\":\"%s\",\"config\":\"%s\",\"flags\":%u,\"cpu_load\":%.5f,\"text_bytes\":%u,\"total_bits\":%u,\"injections\":%llu,"
                "\"loss\":{\"bits\":%.2f,\"err\":%.2f},\"silent\":{\"bits\":%.2f,\"err\":%.2f},\"targets\":[",
                r.name.c_str(), config_string(r.cfg).c_str(), r.cfg, r.cpu_load, r.text_bytes, r.total_bits,
                (unsigned long long)r.injections, r.loss.bits, r.loss.err, r.silent.bits, r.silent.err);
  std::string s = b;
  for (size_t i = 0; i < r.targets.size(); i++) {
    const TargetReport& t = r.targets[i];
    std::snprintf(b, sizeof b,
                  "%s{\"target\":\"%s\",\"bits\":%u,\"n\":%llu,\"weight\":%.6f,\"masked\":%llu,\"recovered\":%llu,\"deviated\":%llu,"
                  "\"lost\":%llu,\"silent\":%llu,\"detected\":%llu,\"latency_us\":%.1f}",
                  i ? "," : "", target_name(t.target), t.bits, (unsigned long long)t.n, t.weight, (unsigned long long)t.count[0],
                  (unsigned long long)t.count[1], (unsigned long long)t.count[2], (unsigned long long)t.count[3],
                  (unsigned long long)t.silent, (unsigned long long)t.detected, t.mean_latency_us);
    s += b;
  }
  return s + "]}";
}

int cmd_campaign(const Args& a) {
  const u64 missions = a.num<u64>("--missions", 4, 1, 64);
  std::optional<std::ofstream> json, csv;
  if (a.has("--json")) json = open_out(a.str("--json", ""));
  if (a.has("--csv")) { csv = open_out(a.str("--csv", "")); *csv << "config,target,bit,cycle,mission,outcome,detected,latency_cycles,how\n"; }
  std::string out;
  for (const std::string& name : config_list(a.str("--config", "all"))) {
    CampaignSpec s;
    s.cfg = config_arg(name);
    s.name = name;
    s.per_target = a.num<u64>("--n", 500, 1, 10000000);
    s.seed = a.num<u64>("--seed", 1, 0, ~0ull);
    s.width = a.has("--double") ? 2 : 1;
    s.engine.threads = a.num<unsigned>("--threads", 0, 0, 1024);
    s.missions.clear();
    for (u64 i = 1; i <= missions; i++) s.missions.push_back(i);
    std::vector<std::pair<Fault, Result>> raw;
    const CampaignReport r = run_campaign(s, csv ? &raw : nullptr);

    std::printf("\n%s (%s): cpu load %.1f%%, %llu injections in %.1f s\n", name.c_str(), config_string(r.cfg).c_str(), 100 * r.cpu_load,
                (unsigned long long)r.injections, r.seconds);
    std::printf("  %-9s %7s %9s %9s %9s %9s %12s\n", "target", "bits", "masked", "recovered", "deviated", "lost", "latency");
    for (const TargetReport& t : r.targets)
      std::printf("  %-9s %7u %8.2f%% %8.2f%% %8.2f%% %8.2f%% %9.0f us\n", target_name(t.target), t.bits, 100 * t.rate(Outcome::Masked),
                  100 * t.rate(Outcome::Recovered), 100 * t.rate(Outcome::Deviated), 100 * t.rate(Outcome::Lost), t.mean_latency_us);
    std::printf("  critical bits: loss %.0f +/- %.0f, silent corruption %.0f +/- %.0f (of %u)\n", r.loss.bits, r.loss.err, r.silent.bits,
                r.silent.err, r.total_bits);
    std::fflush(stdout);
    out += (out.empty() ? "" : ",\n") + json_report(r);
    static const char* const how[] = {"full", "converged", "overwritten", "never-read"};
    if (csv)
      for (const auto& [f, res] : raw)
        *csv << name << ',' << target_name(f.target) << ',' << f.bit << ',' << f.cycle << ',' << f.mission + 1 << ','
             << outcome_name(res.outcome) << ',' << res.detected << ',' << res.detect_latency << ',' << how[res.how] << '\n';
  }
  if (json) *json << "[\n" << out << "\n]\n";
  return 0;
}

int cmd_storm(const Args& a) {
  std::vector<double> flux;
  for (const std::string& f : split(a.str("--flux", "1,10,100"))) flux.push_back(Args::parse<double>(f, "--flux", 0, 1e9));
  std::optional<std::ofstream> json;
  if (a.has("--json")) json = open_out(a.str("--json", ""));
  std::string out;
  for (const std::string& name : config_list(a.str("--config", "all"))) {
    const u32 cfg = config_arg(name);
    for (const double f : flux) {
      StormSpec s{cfg, f, a.num<u64>("--runs", 200, 1, 1000000), a.num<u64>("--seed", 1, 0, ~0ull), a.num<double>("--mbu", 0, 0, 1),
                  a.num<unsigned>("--threads", 0, 0, 1024)};
      const StormReport r = run_storm(s);
      const Interval ok = wilson(r.landed, r.runs);
      std::printf("%-10s flux %8.2f  upsets/mission %8.1f  landed %5.1f%%  [%.1f, %.1f]\n", name.c_str(), f,
                  (double)r.upsets / (double)r.runs, 100 * ok.p, 100 * ok.lo, 100 * ok.hi);
      std::fflush(stdout);
      char b[256];
      std::snprintf(b, sizeof b, "%s{\"name\":\"%s\",\"flux\":%g,\"runs\":%llu,\"landed\":%llu,\"upsets\":%llu,\"lo\":%.5f,\"hi\":%.5f}",
                    out.empty() ? "" : ",\n", name.c_str(), f, (unsigned long long)r.runs, (unsigned long long)r.landed,
                    (unsigned long long)r.upsets, ok.lo, ok.hi);
      out += b;
    }
  }
  if (json) *json << "[\n" << out << "\n]\n";
  return 0;
}

int cmd_hotspots(const Args& a) {
  CampaignSpec s;
  s.cfg = config_arg(a.str("--config", "watchdog"));
  if (s.cfg & CFG_ECC) fail("hotspots ranks unprotected memory; pick a config without ecc");
  s.per_target = a.num<u64>("--n", 5000, 1, 10000000);
  s.seed = a.num<u64>("--seed", 1, 0, ~0ull);
  s.targets = 1u << (u32)Target::Ram;
  std::optional<std::ofstream> json;
  if (a.has("--json")) json = open_out(a.str("--json", ""));
  std::vector<std::pair<Fault, Result>> raw;
  const CampaignReport r = run_campaign(s, &raw);
  const TargetReport& t = r.targets.at(0);

  struct Row { u64 n = 0, lost = 0, deviated = 0, recovered = 0; };
  std::map<std::string, Row> rows;
  for (const auto& [f, res] : raw) {
    Row& row = rows[symbolize(firmware_for(s.cfg), RAM_BASE + f.bit / 32 * 4)];
    row.n++;
    row.lost += res.outcome == Outcome::Lost;
    row.deviated += res.outcome == Outcome::Deviated;
    row.recovered += res.outcome == Outcome::Recovered;
  }
  std::vector<std::pair<std::string, Row>> order(rows.begin(), rows.end());
  std::stable_sort(order.begin(), order.end(), [](auto& x, auto& y) {
    return std::pair(x.second.lost, x.second.recovered) > std::pair(y.second.lost, y.second.recovered); });
  const double scale = t.weight * t.bits / (double)t.n;
  std::printf("live fraction of SRAM: %.2f%% of all (bit, cycle) pairs\n", 100 * t.weight);
  std::printf("%-16s %12s %12s %12s %12s\n", "symbol", "live bits", "fatal bits", "deviating", "recovered");
  std::string out;
  for (const auto& [name, row] : order) {
    std::printf("%-16s %12.1f %12.1f %12.1f %12.1f\n", name.c_str(), (double)row.n * scale, (double)row.lost * scale,
                (double)row.deviated * scale, (double)row.recovered * scale);
    char b[256];
    std::snprintf(b, sizeof b, "%s{\"symbol\":\"%s\",\"n\":%llu,\"live\":%.2f,\"lost\":%.2f,\"deviated\":%.2f,\"recovered\":%.2f}",
                  out.empty() ? "" : ",\n", name.c_str(), (unsigned long long)row.n, (double)row.n * scale, (double)row.lost * scale,
                  (double)row.deviated * scale, (double)row.recovered * scale);
    out += b;
  }
  if (json) *json << "[\n" << out << "\n]\n";
  return 0;
}

int cmd_disasm(const Args& a) {
  const FirmwareImage& fw = firmware_for(config_arg(a.str("--config", "bare")));
  u32 next = 0, code_end = 0;
  for (u32 i = 0; i < fw.symbol_count; i++) if (std::strcmp(fw.symbols[i].name, "defs") == 0) code_end = fw.symbols[i].addr;
  for (u32 pc = ROM_BASE; pc < code_end; pc += 4) {
    while (next < fw.symbol_count && fw.symbols[next].addr <= pc) std::printf("\n%s:\n", fw.symbols[next++].name);
    char text[64];
    disassemble(fw.rom[(pc - ROM_BASE) / 4], pc, text);
    std::printf("  %05x  %08x  %s\n", pc, fw.rom[(pc - ROM_BASE) / 4], text);
  }
  return 0;
}

int run(int argc, char** argv) {
  const std::string cmd = argc > 1 ? argv[1] : "help";
  const auto args = [&](const std::map<std::string, bool>& spec) { return Args(argc, argv, spec); };
  if (cmd == "fly") return cmd_fly(args({{"--config", true}, {"--seed", true}, {"--trace", false}, {"--events", false}}));
  if (cmd == "inject")
    return cmd_inject(args({{"--config", true}, {"--seed", true}, {"--target", true}, {"--bit", true}, {"--at", true}, {"--double", false}}));
  if (cmd == "campaign")
    return cmd_campaign(args({{"--config", true}, {"--n", true}, {"--seed", true}, {"--missions", true}, {"--double", false},
                              {"--threads", true}, {"--json", true}, {"--csv", true}}));
  if (cmd == "storm")
    return cmd_storm(args({{"--config", true}, {"--flux", true}, {"--runs", true}, {"--seed", true}, {"--mbu", true},
                           {"--threads", true}, {"--json", true}}));
  if (cmd == "hotspots") return cmd_hotspots(args({{"--config", true}, {"--n", true}, {"--seed", true}, {"--json", true}}));
  if (cmd == "bench") return cmd_bench(args({{"--json", true}}).str("--json", ""));
  if (cmd == "disasm") return cmd_disasm(args({{"--config", true}}));
  if (cmd == "profiles") {
    for (const Profile& p : PROFILES) std::printf("%-10s %-28s %s\n", p.name, config_string(p.cfg).c_str(), p.summary);
    return 0;
  }
  if (cmd == "help" || cmd == "--help" || cmd == "-h") { std::fputs(USAGE, stdout); return 0; }
  fail("unknown command '" + cmd + "'");
}

}  // namespace

int main(int argc, char** argv) {
  try {
    return run(argc, argv);
  } catch (const std::invalid_argument& e) {
    std::fprintf(stderr, "bitfall: %s\n", e.what());
    return 2;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "bitfall: internal error: %s\n", e.what());
    return 70;
  }
}
