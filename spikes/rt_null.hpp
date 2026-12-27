// The patched engine (rt_null_engine.patch) on the null driver. No audio device.
#pragma once
#include "rt_kernels.hpp"
#include <gc/gc.h>

namespace rt_null
{
  using rt_probe::require;

  inline void select(cfaust::rt_score_fn f)
  {
    std::lock_guard<std::mutex> const l{ cfaust::eng.control };
    require(cfaust::eng.driver == cfaust::driver_kind::none, "stop audio before choosing a kernel");
    cfaust::rt_score = f;
  }
  inline void select_cpp() { select(&cfaust::likeness); }

  // Before the driver starts.
  inline void prepare(int seconds, int block)
  {
    cfaust::rt_on = false;
    cfaust::rt_blocks.assign(size_t(seconds + 5) * 48000 / block, {});
    cfaust::rt_searches.assign(100000, 0);
    cfaust::rt_block_count = 0;
    cfaust::rt_search_count = 0;
  }
  inline void begin() { cfaust::reset_stats(); cfaust::rt_on = true; }
  inline void end() { cfaust::rt_on = false; }

  inline int at(std::vector<int> const &v, double q) { return v.empty() ? 0 : v[size_t(q * double(v.size() - 1))]; }
  inline void print(char const *name, std::vector<int> &v)
  {
    std::sort(v.begin(), v.end());
    std::printf(" :%s {:p50 %d :p99 %d :p999 %d :max %d}", name, at(v, .5), at(v, .99), at(v, .999), at(v, 1));
  }

  inline int last_p50[2], last_p999[2];

  // After the driver stopped. Times in ns.
  inline void report(int typed, char const *load, int block, int round, long long dropped)
  {
    auto const &e = cfaust::eng;
    size_t const n = cfaust::rt_block_count;
    require(n > 0 && n < cfaust::rt_blocks.size(), "trace empty or full");
    require(!cfaust::rt_registered, "the driver thread is registered with the GC");
    int const period = int(1e9 * block / 48000);
    std::vector<int> late, took, cpu, search(cfaust::rt_searches.begin(), cfaust::rt_searches.begin() + long(cfaust::rt_search_count.load()));
    int missed = 0, slow = 0, cpu_over = 0;
    for(size_t i = 0; i < n; ++i)
    {
      auto const &b = cfaust::rt_blocks[i];
      late.push_back(b.late); took.push_back(b.took); cpu.push_back(b.cpu);
      missed += b.late + b.took > period; // finished after the deadline
      slow += b.took > period;            // the render alone was too long
      cpu_over += b.cpu > period;         // and not because it was preempted
    }
    std::printf("{:run :%s :load :%s :block %d :round %d :blocks %zu :period %d", typed ? "typed" : "cpp", load, block, round, n, period);
    print("took", took); print("cpu", cpu); print("late", late); print("search", search);
    std::printf(" :searches %zu :missed %d :render-over %d :cpu-over %d :xruns %lld :bad %lld :audio-frees %d :dropped %lld :p999-of-budget %.3f}\n",
                search.size(), missed, slow, cpu_over, e.xruns.load(), e.bad_samples.load(), cfaust::audio_thread_frees.load(), dropped,
                double(at(took, .999)) / period);
    last_p50[typed] = at(took, .5);
    last_p999[typed] = at(took, .999);
    std::fflush(stdout);
  }
  inline void pair(char const *load, int block, int round)
  {
    double const a = double(last_p50[1]) / last_p50[0], b = double(last_p999[1]) / last_p999[0];
    std::printf("{:pair %d :load :%s :block %d :p50-ratio %.3f :p999-ratio %.3f :within-10-percent %s}\n",
                round, load, block, a, b, a <= 1.1 && b <= 1.1 ? "true" : "false");
    std::fflush(stdout);
  }

  // Continues a hash over everything the engine rendered in the last capture.
  inline std::uint32_t hash;
  inline void hash_reset() { hash = 2166136261u; }
  inline void hash_capture(int frames)
  {
    cfaust::capture(frames, 256);
    hash = hash * 31u + rt_probe::fingerprint(cfaust::eng.captured.data(), 2 * frames);
  }
  inline long long hash_value() { return hash; }
}
