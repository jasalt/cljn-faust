// Kernels on an ordinary std::thread, which the GC doesn't know. No audio device.
#pragma once
#include "rt_kernels.hpp"
#include "rt_controls.hpp"
#include "concurrent.hpp"
#include <csignal>
#include <ctime>
#include <dlfcn.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

extern "C" int GC_thread_is_registered(void);

namespace rt_worker
{
  using namespace rt_probe;

  // --- Every instruction of one call, by single-stepping (x86-64 trap flag).
  // Sees direct, inlined and JIT code alike, unlike interposing a library.
  struct watched { char const *name; std::uintptr_t at; long hits; };
  inline watched watch[6];
  inline std::uintptr_t volatile entry, base;
  inline long volatile steps, calls, syscalls;
  inline int volatile phase; // 0 idle, 1 looking for entry, 2 inside, 3 returned

  // Touches only the globals above.
  inline void on_trap(int, siginfo_t *, void *context)
  {
    auto &r = static_cast<ucontext_t *>(context)->uc_mcontext.gregs;
    auto const ip = std::uintptr_t(r[REG_RIP]), sp = std::uintptr_t(r[REG_RSP]);
    if(phase == 0) { phase = 1; r[REG_EFL] |= 0x100; return; }
    if(phase == 1 && ip == entry) { phase = 2; base = sp; }
    if(phase != 2) return;
    if(sp > base) { phase = 3; r[REG_EFL] &= ~0x100LL; return; }
    steps = steps + 1;
    auto const *c = reinterpret_cast<unsigned char const *>(ip);
    if(c[0] == 0x0f && c[1] == 0x05) syscalls = syscalls + 1;
    if((c[0] & 0xf0) == 0x40) ++c; // REX prefix
    if(c[0] == 0xe8 || (c[0] == 0xff && ((c[1] >> 3) & 7) == 2)) calls = calls + 1;
    for(auto &w : watch) w.hits += w.at == ip;
  }

  template<class F>
  inline void trace(void const *f, F call)
  {
    for(auto &w : watch) w.hits = 0;
    entry = reinterpret_cast<std::uintptr_t>(f);
    steps = calls = syscalls = phase = 0;
    struct sigaction now{}, before{};
    now.sa_sigaction = &on_trap;
    now.sa_flags = SA_SIGINFO;
    sigaction(SIGTRAP, &now, &before);
    raise(SIGTRAP);
    call();
    bool const returned = phase == 3;
    sigaction(SIGTRAP, &before, nullptr);
    require(returned, "trace did not see the call return");
  }

  inline void print_trace(char const *name, int n)
  {
    std::printf("{:trace :%s :n %d :registered %s :instructions %ld :calls %ld :syscalls %ld :hits {",
                name, n, GC_thread_is_registered() ? "true" : "false", steps, calls, syscalls);
    for(auto &w : watch) std::printf(" :%s %ld", w.name, w.hits);
    std::puts("}}");
  }

  [[gnu::noinline]] inline void syscall_control() { rt_controls::sink = reinterpret_cast<void *>(::syscall(SYS_gettid)); }

  // On the registered main thread. The probe must find what it is meant to find.
  inline void check_probe()
  {
    auto sym = [](char const *s) { return reinterpret_cast<std::uintptr_t>(dlsym(RTLD_DEFAULT, s)); };
    watch[0] = { "malloc", sym("malloc"), 0 };
    watch[1] = { "free", sym("free"), 0 };
    watch[2] = { "new", sym("_Znwm"), 0 };
    watch[3] = { "gc-malloc", reinterpret_cast<std::uintptr_t>(&GC_malloc), 0 };
    watch[4] = { "mutex-lock", sym("pthread_mutex_lock"), 0 };
    watch[5] = { "runtime", reinterpret_cast<std::uintptr_t>(&jank::runtime::current_time), 0 };
    GC_gcollect(); // so that the allocation below doesn't start one
    rt_controls::positive(); // resolve symbols first
    trace(reinterpret_cast<void const *>(&rt_controls::positive), [] { rt_controls::positive(); });
    print_trace("control", 0);
    for(auto &w : watch) require(w.hits > 0, w.name);
    require(calls > 0, "probe missed calls");
    trace(reinterpret_cast<void const *>(&syscall_control), [] { syscall_control(); });
    print_trace("syscall-control", 0);
    require(syscalls == 1, "probe missed a syscall");
  }

  // --- The worker
  inline std::thread worker;
  inline std::atomic<bool> finished{ false };
  inline std::string error;

  template<class F>
  inline void launch(F body)
  {
    finished = false;
    error.clear();
    worker = std::thread([body] {
      try { cfaust::flush_denormals const ftz; body(); }
      catch(std::exception const &e) { error = e.what(); }
      finished = true;
    });
  }
  inline bool done() { return finished; }
  inline void wait_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
  inline void finish()
  {
    worker.join();
    if(!error.empty()) throw std::runtime_error(error);
  }

  // The very first call of the kernel in the process, then other inputs.
  inline void trace_kernel(score_fn f)
  {
    launch([f] {
      static window a, b;
      std::uint32_t seed = 7;
      for(auto &x : a) x = next(seed);
      for(auto &x : b) x = next(seed);
      auto one = [&](char const *name, int n) {
        float volatile result;
        trace(reinterpret_cast<void const *>(f), [&] { result = f(a.data(), b.data(), n); });
        print_trace(name, n);
        require(calls == 0 && syscalls == 0, "the kernel made a call");
        for(auto &w : watch) require(w.hits == 0, w.name);
        require(result == rt_probe::old_likeness(a.data(), b.data(), n), "score differs");
      };
      require(!GC_thread_is_registered(), "the worker is registered with the GC");
      one("first-call", 1024);
      one("noise", 256);
      b.fill(0); one("silence", 1024);
      b.fill(std::numeric_limits<float>::quiet_NaN()); one("nan", 1024);
      b.fill(std::numeric_limits<float>::infinity()); one("infinity", 1024);
    });
  }

  // voice::line_up before cljn-faust-1bk, with the score behind a pointer; same result, checked below.
  [[gnu::noinline]] inline int search(score_fn const volatile &score, cfaust::voice const &v, float const *heard)
  {
    using namespace cfaust;
    float sums[match_frames / coarse]{};
    for(int i = 0; i < match_frames; ++i) sums[i / coarse] += heard[i];
    int at = 0;
    float best = -1;
    for(int k = 0; k <= (lead_frames - match_frames) / coarse; ++k)
    {
      float const l = score(sums, v.lead_coarse.data() + k, match_frames / coarse);
      if(l > best) { best = l; at = k * coarse; }
    }
    int const from = std::max(0, at - coarse), to = std::min(lead_frames - match_frames, at + coarse);
    best = -1;
    for(int k = from; k <= to; ++k)
    {
      float const l = score(heard, v.lead_mix.data() + k, match_frames);
      if(l > best) { best = l; at = k; }
    }
    return best > 0.5f ? at + match_frames : 0;
  }

  constexpr int runs = 100000, chunk = 100;
  inline cfaust::voice *lead;
  inline std::vector<long long> times[2];
  struct tally { long long first, cpu, p50, p999; };
  inline int pairs_ok, late[2];

  inline void prepare()
  {
    lead = new cfaust::voice; // kept until exit
    lead->lead.resize(1);
    lead->lead_mix.resize(cfaust::lead_frames);
    lead->lead_coarse.assign(cfaust::lead_frames / cfaust::coarse, 0.f);
    std::uint32_t seed = 42;
    for(int i = 0; i < cfaust::lead_frames; ++i)
      lead->lead_coarse[i / cfaust::coarse] += lead->lead_mix[i] = next(seed);
    for(auto &t : times) t.assign(runs, 0);
  }

  inline long long cpu_ns()
  {
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
  }

  // One paired run on a fresh thread. C++ and typed alternate every 100
  // searches, so both meet the same load; which goes first alternates too.
  inline void start_run(score_fn typed, int busy, int round)
  {
    char const *load = busy ? "busy" : "none";
    launch([=] {
      score_fn const volatile fs[] = { &rt_probe::old_likeness, typed };
      tally all[2]{};
      float const *p = lead->lead_mix.data();
      auto heard = [&](int i) { return p + (i * 7) % 1281; };
      auto timed = [&](int k, int i) {
        auto const begin = clock::now();
        int const got = search(fs[k], *lead, heard(i));
        auto const end = clock::now();
        if(got != cfaust::match_frames + (i * 7) % 1281) error = "wrong position";
        return (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count();
      };
      for(int j = 0; j < 2; ++j) { int const k = (round + j) % 2; all[k].first = timed(k, 0); }
      for(int i = 0; i < 1000; ++i) for(int k = 0; k < 2; ++k) timed(k, i);
      rusage before, after;
      getrusage(RUSAGE_THREAD, &before);
      for(int at = 0; at < runs; at += chunk)
        for(int j = 0; j < 2; ++j)
        {
          int const k = (round + at / chunk + j) % 2;
          auto const cpu = cpu_ns();
          for(int i = at; i < at + chunk; ++i) times[k][i] = timed(k, i);
          all[k].cpu += cpu_ns() - cpu;
        }
      getrusage(RUSAGE_THREAD, &after);
      // Measuring is over: sorting and printing may allocate.
      for(int k = 0; k < 2; ++k)
      {
        auto &t = times[k];
        std::sort(t.begin(), t.end());
        all[k].p50 = t[runs/2-1];
        all[k].p999 = t[runs*999LL/1000-1];
        auto const over = t.end() - std::upper_bound(t.begin(), t.end(), 1333333LL);
        late[k] += int(over);
        std::printf("{:search :%s :load :%s :round %d :runs %d :ns {:first %lld :p50 %lld :p99 %lld :p999 %lld :max %lld :cpu-mean %lld} :over-64-frames %ld}\n",
                    k ? "typed" : "cpp", load, round, runs, all[k].first, all[k].p50, t[runs*99LL/100-1],
                    all[k].p999, t.back(), all[k].cpu / runs, long(over));
      }
      bool const ok = all[1].p50 <= 1.1 * all[0].p50 && all[1].p999 <= 1.1 * all[0].p999;
      pairs_ok += ok;
      std::printf("{:pair %d :load :%s :p50-ratio %.3f :p999-ratio %.3f :within-10-percent %s :preempted %ld :waited %ld :faults %ld}\n",
                  round, load, double(all[1].p50) / all[0].p50, double(all[1].p999) / all[0].p999, ok ? "true" : "false",
                  after.ru_nivcsw - before.ru_nivcsw, after.ru_nvcsw - before.ru_nvcsw, after.ru_minflt - before.ru_minflt);
    });
  }

  inline void check_search(score_fn typed)
  {
    cfaust::flush_denormals const ftz;
    for(score_fn f : { score_fn(&rt_probe::old_likeness), typed })
      for(int i = 0; i <= 1280; ++i)
      {
        float const *heard = lead->lead_mix.data() + i;
        require(search(f, *lead, heard) == old_line_up(*lead, heard), "search differs from old_line_up");
      }
  }

  inline void start_compiles() { conc::stop = false; conc::compiles = 0; conc::start(); }
  inline void stop_compiles() { conc::stop = true; conc::worker.join(); }

  inline void summary(int busy, int evals, int collections)
  {
    char const *load = busy ? "busy" : "none";
    std::printf("{:summary :%s :pairs-within-10-percent %d :over-64-frames {:cpp %d :typed %d} :evals %d :collections %d :faust-compiles %d :faust-failed %d}\n",
                load, pairs_ok, late[0], late[1], evals, collections, conc::compiles.load(), conc::bad.load());
    std::fflush(stdout);
    pairs_ok = late[0] = late[1] = 0;
  }
}
