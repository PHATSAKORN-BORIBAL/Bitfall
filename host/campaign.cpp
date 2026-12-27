#include "campaign.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include "firmware_images.h"

namespace bf {

const char* outcome_name(Outcome o) {
  static const char* const names[] = {"masked", "recovered", "deviated", "lost"};
  return names[(u32)o];
}

const std::vector<Profile> PROFILES = {
    {"bare", 0, "no protection at all"},
    {"watchdog", CFG_WDT, "hardware watchdog only"},
    {"isolated", CFG_WDT | CFG_ISOLATE, "+ memory-protected tasks that restart alone"},
    {"ecc", CFG_WDT | CFG_ISOLATE | CFG_ECC, "+ SEC-DED memory with scrubbing"},
    {"shadow", CFG_WDT | CFG_ISOLATE | CFG_SHADOW, "isolated + compiler shadow registers"},
    {"hardened", CFG_WDT | CFG_ISOLATE | CFG_ECC | CFG_SHADOW, "ECC + shadow registers"},
    {"lockstep", CFG_WDT | CFG_ISOLATE | CFG_ECC | CFG_LOCKSTEP, "ECC + dual-core lockstep"},
};

static const struct { const char* name; u32 flag; } FLAGS[] = {
    {"ecc", CFG_ECC}, {"wdt", CFG_WDT}, {"isolate", CFG_ISOLATE}, {"lockstep", CFG_LOCKSTEP}, {"shadow", CFG_SHADOW}};

bool parse_config(const std::string& text, u32& cfg) {
  for (const Profile& p : PROFILES)
    if (text == p.name) { cfg = p.cfg; return true; }
  // Otherwise a '+'-separated flag list. A lone "ecc" means the profile above.
  u32 out = 0;
  size_t at = 0;
  while (at <= text.size()) {
    const size_t plus = std::min(text.find('+', at), text.size());
    const std::string word = text.substr(at, plus - at);
    bool known = word == "none";
    for (const auto& f : FLAGS) if (word == f.name) { out |= f.flag; known = true; }
    if (!known) return false;
    at = plus + 1;
  }
  cfg = out;
  return true;
}

std::string config_string(u32 cfg) {
  std::string s;
  for (const auto& f : FLAGS) if (cfg & f.flag) s += (s.empty() ? "" : "+") + std::string(f.name);
  return s.empty() ? "none" : s;
}

// ---- Golden run ------------------------------------------------------------
// First access to every register and SRAM byte lane within one snapshot period.
struct FirstUse {
  u32 reg_seen = 0, reg_read = 0;
  std::vector<u64> lane_seen = std::vector<u64>(RAM_SIZE / 64), lane_read = std::vector<u64>(RAM_SIZE / 64);
};

struct Tracer : NoHooks {
  std::vector<std::vector<Golden::Access>>* log = nullptr;
  std::vector<FirstUse>* slots = nullptr;

  void reg(u32 r, bool read) {
    FirstUse& f = slots->back();
    if (f.reg_seen >> r & 1) return;
    f.reg_seen |= 1u << r;
    if (read) f.reg_read |= 1u << r;
  }
  void retire(const Machine&, const MemWb& w) { if (writes_rd(w.instr)) reg(rd(w.instr), false); }
  void reg_read(const Machine&, u32 r) { reg(r, true); }
  void ram(const Machine& m, u32 word, u32 lanes, bool write) {
    if (log) (*log)[word].push_back({(u32)m.cycle, (u8)lanes, write});
    FirstUse& f = slots->back();
    for (u32 b = 0; b < 4; b++) {
      if (!(lanes >> b & 1)) continue;
      const u32 lane = word * 4 + b;
      const u64 bit = 1ull << (lane % 64);
      if (f.lane_seen[lane / 64] & bit) continue;
      f.lane_seen[lane / 64] |= bit;
      if (!write) f.lane_read[lane / 64] |= bit;
    }
  }
};

// True if some flash word, decoded as an instruction, could touch PMP entries 4-7.
// Only flash is executable, so "no such word" means no run can ever use them.
static bool rom_uses_spare_pmp(const u32* rom) {
  for (u32 i = 0; i < ROM_WORDS; i++) {
    if (!is_csr(rom[i])) continue;
    const u32 csr = rom[i] >> 20;
    if (csr == CSR_PMPCFG1 || (csr >= CSR_PMPADDR0 + 4 && csr < CSR_PMPADDR0 + PMP_N)) return true;
  }
  return false;
}

Golden::Golden(u32 cfg, u64 seed, const EngineOptions& opt) : cfg_(cfg), opt_(opt), end_(std::make_unique<Machine>()) {
  Machine& m = *end_;
  const u32* rom = firmware_for(cfg).rom;
  machine_init(m, cfg, seed);
  // With ECC every read also checks and may rewrite the word, so a flipped bit is
  // never silently "dead"; those faults are always simulated.
  const bool trace_ram = opt.prune && !(cfg & CFG_ECC);
  if (trace_ram) trace_.resize(RAM_WORDS);
  std::vector<FirstUse> first;
  Tracer tracer;
  tracer.log = trace_ram ? &trace_ : nullptr;
  tracer.slots = &first;
  snaps_.reserve(700);
  while (!m.done) {
    snaps_.push_back(m);
    const u64 until = m.cycle + opt.snapshot_period;
    if (trace_ram || opt.liveness) { first.emplace_back(); machine_run(m, rom, until, tracer); }
    else machine_run(m, rom, until);
  }
  if (opt.liveness) analyse_liveness(first);
  spare_pmp_dead_ = opt.liveness && !rom_uses_spare_pmp(rom);

  if (trace_ram) {
    u64 total = 0;
    for (u32 w = 0; w < RAM_WORDS; w++)
      for (u32 b = 0; b < 4; b++) {
        i64 prev = -1;
        for (const Access& a : trace_[w]) {
          if (!(a.lanes >> b & 1)) continue;
          if (!a.write) live_.push_back({total += (u64)(a.cycle - prev), w * 4 + b, a.cycle});
          prev = a.cycle;
        }
      }
    live_fraction_ = (double)total / ((double)m.cycle * RAM_SIZE);
  }
}

void Golden::analyse_liveness(std::vector<FirstUse>& first) {
  slots_.resize(first.size());
  u32 dead_regs = ~0u;                                       // nothing is read after touchdown
  std::vector<u64> dead_lanes(RAM_SIZE / 64, ~0ull);
  for (size_t i = first.size(); i-- > 0;) {
    const FirstUse& f = first[i];
    dead_regs = (dead_regs | f.reg_seen) & ~f.reg_read;
    for (size_t k = 0; k < dead_lanes.size(); k++) dead_lanes[k] = (dead_lanes[k] | f.lane_seen[k]) & ~f.lane_read[k];
    slots_[i] = {dead_regs, dead_lanes};
  }
}

// Does the faulty machine differ from the golden one only in state that can no
// longer influence anything? If so both futures are identical.
bool Golden::converged(const Machine& m, size_t slot) const {
  const Machine& g = snaps_[slot];
  if (!opt_.liveness) return std::memcmp(&m, &g, COMPARE_BYTES) == 0;
  if (m.act_hash != g.act_hash || m.tlm_hash != g.tlm_hash) return false;   // cheapest test first
  const Slot& live = slots_[slot];
  for (int k = 0; k < 2; k++) {
    Core c = m.core[k];
    const Core& gc = g.core[k];
    for (u32 r = 1; r < 32; r++) if (live.dead_regs >> r & 1) c.regs[r] = gc.regs[r];
    if (spare_pmp_dead_ && c.csr.pmpcfg[1] == 0 && gc.csr.pmpcfg[1] == 0)
      for (int i = 4; i < PMP_N; i++) c.csr.pmpaddr[i] = gc.csr.pmpaddr[i];
    if (std::memcmp(&c, &gc, sizeof c) != 0) return false;
  }
  const auto same = [&](size_t from, size_t to) {
    return std::memcmp((const char*)&m + from, (const char*)&g + from, to - from) == 0;
  };
  if (!same(0, offsetof(Machine, core)) || !same(offsetof(Machine, ecc), COMPARE_BYTES)) return false;
  if (std::memcmp(m.ram, g.ram, sizeof m.ram) == 0) return true;
  if (cfg_ & CFG_ECC) return false;
  for (u32 w = 0; w < RAM_WORDS; w++) {
    const u32 diff = m.ram[w] ^ g.ram[w];
    if (!diff) continue;
    for (u32 b = 0; b < 4; b++) {
      const u32 lane = w * 4 + b;
      if ((diff >> (b * 8) & 0xff) && !(live.dead_lanes[lane / 64] >> (lane % 64) & 1)) return false;
    }
  }
  return true;
}

Fault Golden::sample_live(u64& rng, u32 mission, u32 width) const {
  const u64 at = (u64)(rng_unit(rng) * (double)live_.back().end);
  const auto it = std::upper_bound(live_.begin(), live_.end(), at, [](u64 v, const LiveSpan& s) { return v < s.end; });
  const u64 cycle = it->last_cycle - (it->end - 1 - at);     // spans end on the reading cycle
  return {Target::Ram, it->lane * 8 + (u32)(rng_unit(rng) * 8), cycle, mission, width};
}

Result Golden::classify(const Machine& m, u64 injected_at, u64 start_active, Result::How how) const {
  Result r{};
  r.how = how;
  r.simulated = m.st.active_cycles - start_active;
  r.detected = m.st.first_detect != 0;
  if (r.detected) r.detect_latency = m.st.first_detect - injected_at;
  const bool landed = how == Result::Converged || m.plant.flight == Flight::Landed;
  const bool same = how == Result::Converged || (m.act_hash == end_->act_hash && m.tlm_hash == end_->tlm_hash);
  r.outcome = !landed ? Outcome::Lost : r.detected ? Outcome::Recovered : same ? Outcome::Masked : Outcome::Deviated;
  return r;
}

Result Golden::run(const Fault& f) const {
  const u32* rom = firmware_for(cfg_).rom;
  u64 start = f.cycle;

  if (!trace_.empty() && f.target == Target::Ram) {
    // Def/use pruning: until the first access that touches this byte lane, the
    // machine evolves exactly like the golden run plus one flipped bit.
    const auto& log = trace_[f.bit / 32];
    const u32 lane = 1u << (f.bit % 32 / 8);
    auto it = std::lower_bound(log.begin(), log.end(), f.cycle, [](const Access& a, u64 c) { return a.cycle < c; });
    while (it != log.end() && !(it->lanes & lane)) ++it;
    if (it == log.end()) return {Outcome::Masked, false, 0, 0, Result::NeverRead};
    if (it->write) return {Outcome::Masked, false, 0, 0, Result::Overwritten};
    start = std::max(f.cycle, it->cycle / opt_.snapshot_period * opt_.snapshot_period);
  }

  thread_local std::unique_ptr<Machine> scratch = std::make_unique<Machine>();
  Machine& m = *scratch;
  if (opt_.fork) std::memcpy((void*)&m, &snaps_[start / opt_.snapshot_period], sizeof m);
  else std::memcpy((void*)&m, &snaps_[0], sizeof m);
  const u64 base_active = m.st.active_cycles;
  machine_run(m, rom, start);
  inject(m, f.target, f.bit);
  if (f.width == 2) flip(m, f.target, neighbour_bit(f.target, f.bit));

  while (!m.done) {
    const u64 slot = m.cycle / opt_.snapshot_period + 1;
    machine_run(m, rom, slot * opt_.snapshot_period);
    if (opt_.converge && !m.done && slot < snaps_.size() && converged(m, slot))
      return classify(m, f.cycle, base_active, Result::Converged);
  }
  return classify(m, f.cycle, base_active, Result::Full);
}

// ---- Statistics ------------------------------------------------------------
Interval wilson(u64 hits, u64 n, double z) {
  if (n == 0) return {0, 0, 1};
  const double N = (double)n, p = (double)hits / N, z2 = z * z;
  const double centre = (p + z2 / (2 * N)) / (1 + z2 / N);
  const double half = z / (1 + z2 / N) * std::sqrt(p * (1 - p) / N + z2 / (4 * N * N));
  return {p, std::max(0.0, centre - half), std::min(1.0, centre + half)};
}

// ---- Campaign --------------------------------------------------------------
std::vector<Fault> sample_faults(const CampaignSpec& s, Target t, const std::vector<std::unique_ptr<Golden>>& golden,
                                 double& weight) {
  std::vector<Fault> out;
  weight = 1;
  const u32 bits = target_bits(t, s.cfg);
  if (!bits) return out;
  // Each target has its own stream, so adding targets never reshuffles others.
  u64 rng = s.seed * 1000003 + (u64)t * 7919 + 17;
  out.reserve(s.per_target);
  const bool live_only = t == Target::Ram && s.engine.importance && s.engine.prune && !(s.cfg & CFG_ECC);
  double live_sum = 0;
  if (live_only) {
    for (const auto& g : golden) live_sum += g->live_fraction();
    weight = live_sum / (double)golden.size();
  }
  for (u64 i = 0; i < s.per_target; i++) {
    if (live_only) {
      // Missions are drawn in proportion to their live share, which keeps every
      // live (bit, cycle) pair equally likely.
      double u = rng_unit(rng) * live_sum;
      u32 mission = 0;
      while (mission + 1 < golden.size() && u >= golden[mission]->live_fraction()) u -= golden[mission++]->live_fraction();
      out.push_back(golden[mission]->sample_live(rng, mission, s.width));
      continue;
    }
    const u32 mission = (u32)(i % golden.size());
    const u32 bit = (u32)(rng_unit(rng) * bits);
    const u64 cycle = (u64)(rng_unit(rng) * (double)golden[mission]->cycles());
    out.push_back({t, bit, cycle, mission, s.width});
  }
  return out;
}

template <class Fn>
static void parallel_for(size_t n, unsigned threads, Fn fn) {
  if (!threads) threads = std::max(1u, std::thread::hardware_concurrency());
  std::atomic<size_t> next{0};
  auto worker = [&] {
    for (size_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < n;) fn(i);
  };
  std::vector<std::jthread> pool;
  for (unsigned t = 1; t < threads; t++) pool.emplace_back(worker);
  worker();
}

CampaignReport run_campaign(const CampaignSpec& s, std::vector<std::pair<Fault, Result>>* raw) {
  const auto t0 = std::chrono::steady_clock::now();
  CampaignReport rep{};
  rep.cfg = s.cfg;
  rep.name = s.name;
  rep.text_bytes = firmware_for(s.cfg).text_bytes;

  std::vector<std::unique_ptr<Golden>> golden(s.missions.size());
  parallel_for(golden.size(), s.engine.threads,
               [&](size_t i) { golden[i] = std::make_unique<Golden>(s.cfg, s.missions[i], s.engine); });
  for (const auto& g : golden) {
    rep.cpu_load += (double)g->end().st.active_cycles / (double)g->cycles() / (double)golden.size();
  }

  double loss_var = 0, silent_var = 0;
  const auto accumulate = [](CrossSection& x, double& var, u64 hits, const TargetReport& t) {
    const Interval i = wilson(hits, t.n);
    const double scale = t.weight * t.bits, half = (i.hi - i.lo) / 2 * scale;
    x.bits += i.p * scale;
    var += half * half;
  };
  for (u32 ti = 0; ti < TARGET_COUNT; ti++) {
    if (!(s.targets >> ti & 1)) continue;
    double weight;
    const std::vector<Fault> faults = sample_faults(s, (Target)ti, golden, weight);
    if (faults.empty()) continue;
    std::vector<Result> results(faults.size());
    parallel_for(faults.size(), s.engine.threads,
                 [&](size_t i) { results[i] = golden[faults[i].mission]->run(faults[i]); });

    TargetReport t{};
    t.target = (Target)ti;
    t.bits = target_bits(t.target, s.cfg);
    t.n = faults.size();
    t.weight = weight;
    double latency = 0;
    for (size_t i = 0; i < results.size(); i++) {
      const Result& r = results[i];
      t.count[(u32)r.outcome]++;
      t.how[r.how]++;
      t.detected += r.detected;
      t.silent += !r.detected && (r.outcome == Outcome::Deviated || r.outcome == Outcome::Lost);
      latency += (double)r.detect_latency;
      rep.simulated_cycles += r.simulated;
      if (raw) raw->push_back({faults[i], r});
    }
    t.mean_latency_us = t.detected ? latency / (double)t.detected * 1e6 / CLOCK_HZ : 0;
    accumulate(rep.loss, loss_var, t.count[(u32)Outcome::Lost], t);
    accumulate(rep.silent, silent_var, t.silent, t);
    rep.total_bits += t.bits;
    rep.injections += t.n;
    rep.targets.push_back(t);
  }
  rep.loss.err = std::sqrt(loss_var);
  rep.silent.err = std::sqrt(silent_var);
  rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  return rep;
}

// ---- Storm -----------------------------------------------------------------
StormReport run_storm(const StormSpec& s) {
  const auto t0 = std::chrono::steady_clock::now();
  const u32* rom = firmware_for(s.cfg).rom;
  u32 bits[TARGET_COUNT], total = 0;
  for (u32 t = 0; t < TARGET_COUNT; t++) total += bits[t] = target_bits((Target)t, s.cfg);
  const double per_cycle = s.upsets_per_mbit_s * total / 1e6 / CLOCK_HZ;

  std::vector<u32> landed(s.runs), upsets(s.runs);
  parallel_for(s.runs, s.threads, [&](size_t i) {
    auto mp = std::make_unique<Machine>();
    Machine& m = *mp;
    machine_init(m, s.cfg, s.seed * 100000 + i);
    u64 rng = s.seed * 0x9e3779b9ull + i * 0x100000001ull;
    double arrival = 0;
    while (!m.done) {
      arrival += per_cycle > 0 ? -std::log(1 - rng_unit(rng)) / per_cycle : 1e18;
      machine_run(m, rom, arrival < 1e18 ? (u64)arrival : ~0ull);
      if (m.done) break;
      u32 pick = (u32)(rng_unit(rng) * total), t = 0;
      while (pick >= bits[t]) pick -= bits[t++];
      inject(m, (Target)t, pick);
      if (rng_unit(rng) < s.mbu_fraction) flip(m, (Target)t, neighbour_bit((Target)t, pick));
      upsets[i]++;
    }
    landed[i] = m.plant.flight == Flight::Landed;
  });
  StormReport r{s.runs, 0, 0, 0};
  for (u64 i = 0; i < s.runs; i++) { r.landed += landed[i]; r.upsets += upsets[i]; }
  r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  return r;
}

}  // namespace bf
