// The campaign engine's shortcuts must never change an answer.
#include "campaign.h"
#include <cmath>
#include "check.h"

using namespace bf;

static bool same_outcomes(const std::string& config, u32 width, u64 n) {
  CampaignSpec s;
  parse_config(config, s.cfg);
  s.per_target = n;
  s.width = width;
  s.missions = {3};
  s.engine.importance = false;                       // identical uniform fault list for every engine
  EngineOptions naive = s.engine;
  naive.fork = naive.prune = naive.converge = naive.liveness = false;
  std::vector<std::pair<Fault, Result>> fast, slow;
  run_campaign(s, &fast);
  s.engine = naive;
  s.engine.importance = false;
  run_campaign(s, &slow);
  if (fast.size() != slow.size()) return false;
  u64 skipped = 0;
  for (size_t i = 0; i < fast.size(); i++) {
    const auto& [f, a] = fast[i];
    const Result& b = slow[i].second;
    skipped += a.how != Result::Full;
    if (a.outcome != b.outcome || a.detected != b.detected || a.detect_latency != b.detect_latency) {
      std::printf("    %s: %s bit %u cycle %llu: fast %s (%d) vs naive %s\n", config.c_str(), target_name(f.target), f.bit,
                  (unsigned long long)f.cycle, outcome_name(a.outcome), (int)a.how, outcome_name(b.outcome));
      return false;
    }
  }
  std::printf("    %-9s width %u: %zu faults agree, %llu ended early\n", config.c_str(), width, fast.size(), (unsigned long long)skipped);
  return true;
}
TEST(shortcuts_agree_with_naive_simulation) {
  // `make test` keeps this to about a minute; BITFALL_DEEP=1 runs ten times as many.
  const u64 k = std::getenv("BITFALL_DEEP") ? 10 : 1;
  CHECK(same_outcomes("bare", 1, 30 * k));
  CHECK(same_outcomes("isolated", 1, 30 * k));
  CHECK(same_outcomes("isolated", 2, 20 * k));
  CHECK(same_outcomes("shadow", 1, 15 * k));
  CHECK(same_outcomes("hardened", 1, 15 * k));
  CHECK(same_outcomes("ecc", 2, 15 * k));
  CHECK(same_outcomes("lockstep", 1, 15 * k));
}

TEST(dead_state_really_is_dead) {
  // The default snapshot period is a multiple of the 10 ms tick, so snapshots fall
  // into idle time when registers hold little of value. An odd period puts them in
  // the middle of running code, where a wrong liveness claim does damage.
  for (const char* config : {"bare", "shadow"}) {
    CampaignSpec s;
    parse_config(config, s.cfg);
    s.targets = 1u << (u32)Target::Regs;
    s.per_target = 250;
    s.missions = {2};
    s.engine.snapshot_period = 4999;
    std::vector<std::pair<Fault, Result>> fast, slow;
    run_campaign(s, &fast);
    s.engine.liveness = s.engine.converge = false;
    run_campaign(s, &slow);
    u64 harmful = 0;
    for (size_t i = 0; i < fast.size(); i++) {
      CHECK(fast[i].second.outcome == slow[i].second.outcome && fast[i].second.detected == slow[i].second.detected);
      harmful += slow[i].second.outcome != Outcome::Masked;
    }
    std::printf("    %s: 250 register faults agree, %llu of them not masked\n", config, (unsigned long long)harmful);
  }
}

TEST(importance_sampling_agrees_with_uniform_sampling) {
  CampaignSpec s;
  parse_config("watchdog", s.cfg);
  s.targets = 1u << (u32)Target::Ram;
  s.per_target = 6000;
  s.engine.importance = false;
  const TargetReport uniform = run_campaign(s).targets.at(0);
  s.per_target = 1500;
  s.engine.importance = true;
  const TargetReport weighted = run_campaign(s).targets.at(0);
  CHECK(weighted.weight > 0.01 && weighted.weight < 0.5);
  // Compare the share of silent corruption, the most frequent non-trivial outcome.
  const double p = (double)uniform.silent / (double)uniform.n;
  const double q = weighted.weight * (double)weighted.silent / (double)weighted.n;
  const double sigma = std::sqrt(p * (1 - p) / (double)uniform.n +
                                 weighted.weight * weighted.weight * 0.25 / (double)weighted.n);
  std::printf("    silent corruption per SRAM upset: uniform %.4f, weighted %.4f (3 sigma = %.4f)\n", p, q, 3 * sigma);
  CHECK(std::fabs(p - q) < 3 * sigma);
  CHECK_EQ(weighted.how[Result::NeverRead] + weighted.how[Result::Overwritten], 0ull);   // only live bits are drawn
}

TEST(results_do_not_depend_on_thread_count) {
  CampaignSpec s;
  parse_config("isolated", s.cfg);
  s.per_target = 60;
  std::vector<std::pair<Fault, Result>> one, four;
  s.engine.threads = 1;
  run_campaign(s, &one);
  s.engine.threads = 4;
  run_campaign(s, &four);
  CHECK_EQ(one.size(), four.size());
  for (size_t i = 0; i < one.size(); i++) {
    CHECK(one[i].first.bit == four[i].first.bit && one[i].first.cycle == four[i].first.cycle);
    CHECK(one[i].second.outcome == four[i].second.outcome);
  }
}

TEST(wilson_interval_matches_published_values) {
  const Interval zero = wilson(0, 10), half = wilson(5, 10);
  CHECK(zero.lo == 0 && std::fabs(zero.hi - 0.2775) < 1e-3);
  CHECK(std::fabs(half.lo - 0.2366) < 1e-3 && std::fabs(half.hi - 0.7634) < 1e-3);
  CHECK(wilson(0, 0).hi == 1);
}

TEST(config_parsing) {
  u32 c = 99;
  CHECK(parse_config("none", c) && c == 0);
  CHECK(parse_config("wdt+isolate", c) && c == (CFG_WDT | CFG_ISOLATE));
  CHECK(parse_config("hardened", c) && c == (CFG_WDT | CFG_ISOLATE | CFG_ECC | CFG_SHADOW));
  CHECK(!parse_config("", c));
  CHECK(!parse_config("wdt+", c));
  CHECK(!parse_config("wdt+bogus", c));
}

TEST(storm_is_reproducible_and_monotonic) {
  StormSpec s{0, 0};
  s.runs = 24;
  CHECK_EQ(run_storm(s).landed, 24ull);              // no radiation, no losses
  s.upsets_per_mbit_s = 60;
  const StormReport a = run_storm(s), b = run_storm(s);
  CHECK(a.landed == b.landed && a.upsets == b.upsets);
  CHECK(a.landed < 20);
  s.cfg = CFG_WDT | CFG_ISOLATE | CFG_ECC | CFG_LOCKSTEP;
  CHECK(run_storm(s).landed > a.landed);
}
