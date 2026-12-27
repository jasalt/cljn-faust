// Offline control-thread measurements only. No driver, no changes to the engine.
#pragma once
#include <cljn_faust/engine.hpp>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>

namespace rt_probe
{
  using score_fn = float (*)(float const *, float const *, int);
  using clock = std::chrono::steady_clock;
  using window = std::array<float, cfaust::match_frames>;

  inline void require(bool ok, char const *what)
  {
    if(!ok) throw std::runtime_error(what);
  }

  // A fixed sequence of exactly representable floats, independent of stdlib RNGs.
  inline float next(std::uint32_t &seed)
  {
    seed = seed * 1664525u + 1013904223u;
    return float(int(seed >> 16) - 32768) / 32768.0f;
  }

  inline std::uint32_t fingerprint(float const *p, int n)
  {
    std::uint32_t h = 2166136261u;
    for(int i = 0; i < n; ++i)
    {
      std::uint32_t bits;
      std::memcpy(&bits, p + i, sizeof bits);
      h = (h ^ bits) * 16777619u;
    }
    return h;
  }

  inline void check_scores(score_fn score, int n)
  {
    window a{}, b{};
    for(int i = 0; i < n; ++i) a[i] = i % 2 ? 1.f : -1.f;
    auto check = [&](float expected) {
      auto const ha = fingerprint(a.data(), n), hb = fingerprint(b.data(), n);
      float const actual = score(a.data(), b.data(), n);
      require(std::fabs(actual - expected) <= 1e-5f, "wrong correlation");
      require(ha == fingerprint(a.data(), n) && hb == fingerprint(b.data(), n), "input changed");
    };
    check(0);
    for(float scale : { 1.f, -1.f, 0.5f })
    {
      for(int i = 0; i < n; ++i) b[i] = scale * a[i] + 0.25f;
      check(scale < 0 ? -1 : 1);
    }
    for(float scale : { 0.00009f, 0.00011f })
    {
      for(int i = 0; i < n; ++i) b[i] = scale * a[i];
      check(scale < 0.0001f ? 0 : 1);
    }
    // Never return exceptional values through the Clojure object boundary.
    for(float x : { std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::infinity(),
                    std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::quiet_NaN() })
    {
      b.fill(x);
      check(0);
    }
  }

  template<class F>
  inline void measure(char const *name, int n, int runs, F call)
  {
    std::vector<long long> ns(runs);
    double sum = 0;
    for(int i = 0; i < 1000; ++i) sum += call(i);
    for(int i = 0; i < runs; ++i)
    {
      auto const begin = clock::now();
      auto const result = call(i);
      auto const end = clock::now();
      ns[i] = std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count();
      sum += result;
    }
    std::sort(ns.begin(), ns.end());
    std::printf("{:kernel :%s :n %d :runs %d :ns {:p50 %lld :p99 %lld :p999 %lld :max %lld} :checksum %.12g}\n",
                name, n, runs, ns[runs/2-1], ns[runs*99/100-1], ns[runs*999/1000-1], ns.back(), sum);
  }

  inline void check_alignment()
  {
    cfaust::voice v;
    v.lead.resize(1);
    v.lead_mix.resize(cfaust::lead_frames);
    auto prepare = [&](int period) {
      v.lead_coarse.assign(cfaust::lead_frames / cfaust::coarse, 0.f);
      for(int i = 0; i < cfaust::lead_frames; ++i)
      {
        float const x = float(i % period) - float(period - 1) / 2;
        v.lead_mix[i] = x;
        v.lead_coarse[i / cfaust::coarse] += x;
      }
    };
    prepare(64);
    // Record the existing search, including its boundary limitation: coarse
    // offset zero wins a tie, and the fine scan cannot look left of zero.
    for(int phase = 0; phase < 64; ++phase)
    {
      v.line_up(v.lead_mix.data() + phase);
      int const offset = v.lead_pos - cfaust::match_frames;
      int const expected = phase >= 62 ? 0 : phase;
      require(offset >= 0 && offset % 64 == expected, "periodic alignment changed");
      if(phase % 4 == 0) require(offset == phase, "periodic tie did not choose first match");
    }

    // Alternating signs cancel in every coarse group. Flipping exactly a
    // quarter of the pairs gives a full-resolution correlation of exactly 0.5.
    prepare(2);
    window heard;
    for(int flipped : { 127, 128, 129 })
    {
      for(int i = 0; i < int(heard.size()); ++i)
        heard[i] = v.lead_mix[i] * (i / 2 < flipped ? -1.f : 1.f);
      v.line_up(heard.data());
      require(v.lead_pos == (flipped < 128 ? cfaust::match_frames : 0), "wrong acceptance threshold");
    }
  }

  using gain_fn = float (*)(float const *, float *, int, float, float);

  // Reference for the arithmetic only; scope and recorder remain in the engine.
  inline float gain_clip(float const *in, float *out, int frames, float gain, float step)
  {
    for(int i = 0; i < frames; ++i)
    {
      gain += step;
      for(int c = 0; c < 2; ++c)
        *out++ = std::clamp(*in++ * gain, -1.f, 1.f);
    }
    return gain;
  }

  // Called with an already playing constant stereo graph. Exercise the real
  // driver-block ramp even when the engine splits the block at 256 frames.
  inline void check_gain(gain_fn fn)
  {
    cfaust::set_gain(0);
    cfaust::capture(256, 256);
    float previous = 0;
    for(int n : { 0, 1, 7, 64, 100, 128, 256, 1000 })
      for(float target : { 0.5f, 1.f, 2.f, 0.f })
      {
        std::vector<float> in(2*n + 2, 17.f), out(2*n + 2, 23.f);
        for(int i = 0; i < n; ++i) { in[2*i+1] = 2.f; in[2*i+2] = -0.75f; }
        auto const original = in;
        cfaust::set_gain(target);
        cfaust::capture(n, std::max(n, 1));
        float const step = n ? (target - previous) / n : 0;
        float const final = fn(in.data()+1, out.data()+1, n, previous, step);
        require(in == original && out.front() == 23.f && out.back() == 23.f, "buffer corruption");
        if(n) require(!std::memcmp(out.data()+1, cfaust::eng.captured.data(), 2*n*sizeof(float)), "gain output differs");
        float expected = previous;
        for(int i = 0; i < n; ++i) expected += step;
        require(final == expected, "wrong final gain");
        if(n) previous = target;
      }
  }

  inline void gain_baseline()
  {
    gain_fn volatile fn = &gain_clip;
    check_gain(fn);
    window in{}, out{};
    std::uint32_t seed = 42;
    for(auto &x : in) x = 2 * next(seed);
    for(int n : { 64, 128, 256 })
      measure("gain-pointer", n, 100000, [&](int i) {
        fn(in.data() + (i & 255)*2, out.data(), n, 0.5f, 0.5f/n);
        return out[i % (n*2)];
      });
    std::puts("{:gain :passed}");
  }

  inline void baseline()
  {
    cfaust::flush_denormals const ftz;
    cfaust::voice v;
    v.lead.resize(1); // line_up only tests presence; it reads the two mixes below
    v.lead_mix.resize(cfaust::lead_frames);
    v.lead_coarse.resize(cfaust::lead_frames / cfaust::coarse);
    std::uint32_t seed = 42;
    for(int i = 0; i < cfaust::lead_frames; ++i)
    {
      v.lead_mix[i] = next(seed);
      v.lead_coarse[i / cfaust::coarse] += v.lead_mix[i];
    }
    auto const *p = v.lead_mix.data();
    auto const hash = fingerprint(p, cfaust::lead_frames);
    std::printf("{:seed 42 :lead-hash %u :warmup 1000}\n", hash);
    measure("clock", 0, 100000, [](int i) { return i & 1; });
    // A volatile pointer forces the dispatch control to remain indirect.
    score_fn volatile indirect = &cfaust::likeness;
    for(int n : { 256, 1024 })
    {
      check_scores(indirect, n);
      measure("direct", n, 100000, [&](int i) { return cfaust::likeness(p, p + 1 + (i & 1023), n); });
      measure("pointer", n, 100000, [&](int i) { return indirect(p, p + 1 + (i & 1023), n); });
    }
    window unrelated{};
    for(auto &x : unrelated) x = next(seed);
    v.line_up(unrelated.data());
    require(v.lead_pos == 0, "unrelated lead accepted");
    auto search = [&](int i) {
      int const offset = (i % 321) * cfaust::coarse;
      v.line_up(p + offset);
      return v.lead_pos;
    };
    for(int i = 0; i < 321; ++i)
      require(search(i) == cfaust::match_frames + i * cfaust::coarse, "wrong lead offset");
    measure("line-up", cfaust::match_frames, 10000, search);
    require(hash == fingerprint(p, cfaust::lead_frames), "lead changed");
    check_alignment();
    std::puts("{:baseline :passed}");
  }
}
