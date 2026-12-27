// Speed measurements behind docs/PERFORMANCE.md. Every number printed here is
// measured on the machine that runs it.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include "campaign.h"
#include "firmware_images.h"

namespace bf {

static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

int cmd_bench(const std::string& json_path) {
  std::string json;
  const auto put = [&](const char* key, double v) {
    char b[96];
    std::snprintf(b, sizeof b, "%s\"%s\":%.6g", json.empty() ? "" : ",\n  ", key, v);
    json += b;
  };

  std::printf("simulator, single thread, best of 5 full missions\n");
  auto m = std::make_unique<Machine>();
  for (const char* name : {"bare", "hardened", "lockstep"}) {
    u32 cfg = 0;
    parse_config(name, cfg);
    double best = 1e9;
    for (int i = 0; i < 5; i++) {
      machine_init(*m, cfg, 1);
      const double t = now();
      machine_run(*m, firmware_for(cfg).rom, ~0ull);
      best = std::min(best, now() - t);
    }
    const double mhz = (double)m->st.active_cycles / best / 1e6;
    std::printf("  %-9s %6.1f M cycles/s, %5.1f ms per %.1f s mission (%.0fx real time)\n", name, mhz, best * 1e3,
                (double)m->cycle / CLOCK_HZ, (double)m->cycle / CLOCK_HZ / best);
    put((std::string(name) + "_mcycles_per_s").c_str(), mhz);
    put((std::string(name) + "_mission_ms").c_str(), best * 1e3);
  }

  std::printf("campaign engine, 'watchdog', same 70 uniform faults per target, one thread\n");
  struct Step { const char* key; const char* what; bool fork, prune, converge, liveness; };
  const Step steps[] = {{"naive", "from reset to touchdown", false, false, false, false},
                        {"fork", "+ fork from snapshot", true, false, false, false},
                        {"converge", "+ stop when state is identical", true, false, true, false},
                        {"liveness", "+ ignore provably dead state", true, false, true, true},
                        {"prune", "+ def/use pruning of SRAM", true, true, true, true}};
  double base = 0;
  for (const Step& st : steps) {
    CampaignSpec s;
    parse_config("watchdog", s.cfg);
    s.per_target = 70;
    s.engine.fork = st.fork; s.engine.prune = st.prune; s.engine.converge = st.converge; s.engine.liveness = st.liveness;
    s.engine.importance = false;
    s.engine.threads = 1;
    const CampaignReport r = run_campaign(s);
    if (base == 0) base = (double)r.simulated_cycles;
    std::printf("  %-32s %8.1f M cycles simulated  %6.2f s  (%.1fx less work)\n", st.what, (double)r.simulated_cycles / 1e6, r.seconds,
                base / (double)r.simulated_cycles);
    put((std::string("engine_") + st.key + "_mcycles").c_str(), (double)r.simulated_cycles / 1e6);
    put((std::string("engine_") + st.key + "_s").c_str(), r.seconds);
  }
  if (!json_path.empty()) {
    std::ofstream f(json_path);
    f << "{\n  " << json << "\n}\n";
    if (!f) { std::fprintf(stderr, "bitfall: cannot write '%s'\n", json_path.c_str()); return 1; }
  }
  return 0;
}

}  // namespace bf
