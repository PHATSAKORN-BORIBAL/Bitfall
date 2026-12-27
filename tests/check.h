// Minimal test harness: no dependencies, readable failures, non-zero exit code.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

struct TestCase { std::string name; std::function<void()> run; };
inline std::vector<TestCase>& test_cases() { static std::vector<TestCase> v; return v; }
inline int& test_failures() { static int n = 0; return n; }
struct TestRegistrar { TestRegistrar(const char* n, std::function<void()> f) { test_cases().push_back({n, std::move(f)}); } };

#define TEST(name) \
  static void name(); \
  static const TestRegistrar reg_##name(#name, name); \
  static void name()

#define CHECK(cond) \
  do { if (!(cond)) { std::printf("    %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); test_failures()++; return; } } while (0)

#define CHECK_EQ(a, b) \
  do { const auto va = (a); const auto vb = (b); if (!(va == vb)) { \
    std::printf("    %s:%d: %s == %s failed: 0x%llx vs 0x%llx\n", __FILE__, __LINE__, #a, #b, \
                (unsigned long long)va, (unsigned long long)vb); test_failures()++; return; } } while (0)

int main(int argc, char** argv) {
  const std::string only = argc > 1 ? argv[1] : "";
  int ran = 0;
  for (const TestCase& t : test_cases()) {
    if (!only.empty() && t.name.find(only) == std::string::npos) continue;
    const int before = test_failures();
    std::fflush(stdout);
    t.run();
    std::printf("  %-4s %s\n", test_failures() == before ? "ok" : "FAIL", t.name.c_str());
    ran++;
  }
  std::printf("%d tests, %d failures\n", ran, test_failures());
  return test_failures() || !ran ? 1 : 0;
}
