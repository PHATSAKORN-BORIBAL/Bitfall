// Statistical fault-injection campaigns.
//
// A campaign samples (target, bit, cycle) uniformly per target, runs each fault
// against a fault-free "golden" run of the same mission and classifies the end
// result. Three things make this affordable without changing a single outcome
// (tests/campaign.cpp proves that on the same fault list):
//
//   1. fork      - start from the golden snapshot just before the fault,
//   2. prune     - for unprotected SRAM, the golden access trace already tells us
//                  when a flipped bit is overwritten or never read (def/use),
//   3. converge  - stop as soon as the faulty machine equals the golden snapshot,
//                  ignoring registers and memory the golden run proves are dead
//                  (their next access is a write, or there is none).
//
// Because (2) measures the live fraction of memory exactly, SRAM faults can also be
// drawn from the live part only and weighted back (`importance`), which spends the
// whole sample on faults whose outcome is not already known.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "inject.h"

namespace bf {

struct Fault { Target target; u32 bit; u64 cycle; u32 mission; u32 width; };   // width: 1 or 2 adjacent bits

enum class Outcome : u32 { Masked, Recovered, Deviated, Lost, Count };
constexpr u32 OUTCOME_COUNT = (u32)Outcome::Count;
const char* outcome_name(Outcome o);

struct Result {
  Outcome outcome;
  bool detected;
  u64 detect_latency;     // cycles from injection to first detection, 0 if undetected
  u64 simulated;          // active cycles actually simulated for this fault
  enum How : u32 { Full, Converged, Overwritten, NeverRead } how;
};

struct EngineOptions {
  bool fork = true, prune = true, converge = true, liveness = true, importance = true;
  u64 snapshot_period = 20000;
  unsigned threads = 0;   // 0 = all hardware threads
};

// Fault-free reference for one (configuration, mission seed) pair.
class Golden {
 public:
  Golden(u32 cfg, u64 seed, const EngineOptions& opt);
  const Machine& end() const { return *end_; }
  u64 cycles() const { return end_->cycle; }
  Result run(const Fault& f) const;
  // Fraction of (SRAM bit, cycle) pairs whose next access is a read; 1 if untraced.
  double live_fraction() const { return live_fraction_; }
  Fault sample_live(u64& rng, u32 mission, u32 width) const;

 private:
  struct Access { u32 cycle; u8 lanes; bool write; };
  struct LiveSpan { u64 end; u32 lane, last_cycle; };      // `end` is a running total
  struct Slot { u32 dead_regs; std::vector<u64> dead_lanes; };
  friend struct Tracer;
  void analyse_liveness(std::vector<struct FirstUse>& first);
  bool converged(const Machine& m, size_t slot) const;
  Result classify(const Machine& m, u64 injected_at, u64 start_active, Result::How how) const;

  u32 cfg_;
  EngineOptions opt_;
  std::vector<Machine> snaps_;
  std::unique_ptr<Machine> end_;
  std::vector<std::vector<Access>> trace_;   // per RAM word, in time order
  std::vector<LiveSpan> live_;
  std::vector<Slot> slots_;                  // liveness at each snapshot
  double live_fraction_ = 1;
  bool spare_pmp_dead_ = false;
};

struct Interval { double p, lo, hi; };
Interval wilson(u64 hits, u64 n, double z = 1.959964);

struct TargetReport {
  Target target;
  u32 bits;
  u64 n;
  double weight;             // share of the fault space the n samples represent
  u64 count[OUTCOME_COUNT];
  u64 silent;                // wrong output or loss with no detection
  u64 detected, how[4];
  double mean_latency_us;
  double rate(Outcome o) const {
    const double r = weight * (double)count[(u32)o] / (double)n;
    return o == Outcome::Masked ? r + 1 - weight : r;
  }
};
struct CrossSection { double bits, err; };   // expected critical bits, 95% half-width

struct CampaignReport {
  u32 cfg;
  std::string name;
  std::vector<TargetReport> targets;
  CrossSection loss, silent;
  u32 total_bits;
  double cpu_load, seconds;
  u64 injections, simulated_cycles;
  u32 text_bytes;
};

struct CampaignSpec {
  u32 cfg;
  std::string name;
  u64 per_target = 1000, seed = 1;
  std::vector<u64> missions = {1, 2, 3, 4};
  u32 width = 1;
  u32 targets = ~0u;        // bit set of Target values
  EngineOptions engine;
};

// `weight` receives the share of the target's fault space that the sample covers.
std::vector<Fault> sample_faults(const CampaignSpec& s, Target t, const std::vector<std::unique_ptr<Golden>>& golden,
                                 double& weight);

// "Storm": a full mission under continuous bombardment (Poisson arrivals).
struct StormSpec {
  u32 cfg;
  double upsets_per_mbit_s;
  u64 runs = 200, seed = 1;
  double mbu_fraction = 0;  // share of upsets that flip two adjacent bits
  unsigned threads = 0;
};
struct StormReport { u64 runs, landed, upsets; double seconds; };
StormReport run_storm(const StormSpec& s);

CampaignReport run_campaign(const CampaignSpec& s, std::vector<std::pair<Fault, Result>>* raw = nullptr);

// Named protection profiles, weakest first.
struct Profile { const char* name; u32 cfg; const char* summary; };
extern const std::vector<Profile> PROFILES;
int cmd_bench(const std::string& json_path);

bool parse_config(const std::string& text, u32& cfg);
std::string config_string(u32 cfg);

}  // namespace bf
