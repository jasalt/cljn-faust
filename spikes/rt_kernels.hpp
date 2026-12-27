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

  // The search before cljn-faust-1bk, for comparison: five sums at each offset.
  inline float old_likeness(float const *a, float const *b, int n)
  {
    float sa = 0, sb = 0, aa = 0, bb = 0, ab = 0;
    for(int i = 0; i < n; ++i)
    {
      float const x = a[i], y = b[i];
      sa += x; sb += y; aa += x * x; bb += y * y; ab += x * y;
    }
    float const k = 1.0f / float(n);
    float const va = aa - sa * sa * k, vb = bb - sb * sb * k;
    if(!(va * k > 1e-8f && vb * k > 1e-8f)) return 0;
    return (ab - sa * sb * k) / std::sqrt(va * vb);
  }

  inline int old_line_up(cfaust::voice const &v, float const *heard)
  {
    using namespace cfaust;
    float sums[match_frames / coarse]{};
    for(int i = 0; i < match_frames; ++i) sums[i / coarse] += heard[i];
    int at = 0;
    float best = -1;
    for(int k = 0; k <= (lead_frames - match_frames) / coarse; ++k)
    {
      float const l = old_likeness(sums, v.lead_coarse.data() + k, match_frames / coarse);
      if(l > best) { best = l; at = k * coarse; }
    }
    int const from = std::max(0, at - coarse), to = std::min(lead_frames - match_frames, at + coarse);
    best = -1;
    for(int k = from; k <= to; ++k)
    {
      float const l = old_likeness(heard, v.lead_mix.data() + k, match_frames);
      if(l > best) { best = l; at = k; }
    }
    return best > 0.5f ? at + match_frames : 0;
  }

  // Swaps between two versions of synthetic sounds at many places: does the new
  // search choose what the old one did, and if not, how much worse is it?
  inline void compare_searches()
  {
    constexpr double tau = 6.283185307179586;
    constexpr int total = 8192;
    std::uint32_t seed = 7;
    std::vector<float> noise(total + cfaust::lead_frames);
    for(auto &x : noise) x = next(seed);
    char const *names[]{ "sine", "saw", "chord", "noisy-saw", "noise", "quiet-saw", "dc-saw" };
    for(int kind = 0; kind < 7; ++kind)
    {
      int cases = 0, moved = 0, accept = 0;
      double worst_loss = 0, worst_gain = 0;
      for(double period : { 7.3, 16.0, 31.7, 64.0, 100.4, 218.2, 480.0, 873.1, 1270.0 })
      {
        auto wave = [&](int i, bool edited) -> float {
          double const p = i / period, saw = 2 * (p - std::floor(p)) - 1;
          double const g = edited ? 0.29 : 0.3;
          switch(kind)
          {
            case 0: return float(g * std::sin(tau * p));
            case 1: return float(g * saw);
            case 2: return float(g * (std::sin(tau * p) + std::sin(tau * p * 1.26) + std::sin(tau * p * 1.498)) / 3);
            case 3: return float(g * saw + 0.1 * noise[i + (edited ? 0 : 1000)]);
            case 4: return float(g * noise[edited ? i : i + 37]);
            case 5: return float(2e-4 * saw);
            default: return float(g * saw + 0.5);
          }
        };
        cfaust::voice v;
        v.lead.resize(1);
        v.lead_mix.resize(cfaust::lead_frames);
        for(int i = 0; i < cfaust::lead_frames; ++i) v.lead_mix[i] = wave(i, true);
        v.index_lead();
        for(int start = 0; start < 2000; start += 13)
        {
          window heard;
          for(int i = 0; i < cfaust::match_frames; ++i) heard[i] = wave(start + i, false);
          int const was = old_line_up(v, heard.data());
          v.line_up(heard.data());
          int const now = v.lead_pos;
          ++cases;
          if(was == now) continue;
          if(!was || !now) { ++accept; continue; }
          ++moved;
          // Judge both offsets in double.
          auto score = [&](int pos) {
            double sa = 0, sb = 0, aa = 0, bb = 0, ab = 0, n = cfaust::match_frames;
            for(int i = 0; i < cfaust::match_frames; ++i)
            {
              double const x = heard[i], y = v.lead_mix[pos - cfaust::match_frames + i];
              sa += x; sb += y; aa += x * x; bb += y * y; ab += x * y;
            }
            return (ab - sa * sb / n) / std::sqrt((aa - sa * sa / n) * (bb - sb * sb / n));
          };
          double const d = score(now) - score(was);
          worst_loss = std::max(worst_loss, -d);
          worst_gain = std::max(worst_gain, d);
        }
      }
      std::printf("{:compare :%s :cases %d :moved %d :acceptance-changed %d :most-worse %.3g :most-better %.3g}\n",
                  names[kind], cases, moved, accept, worst_loss, worst_gain);
    }
  }

  inline void check_alignment()
  {
    cfaust::voice v;
    v.lead.resize(1);
    v.lead_mix.resize(cfaust::lead_frames);
    auto prepare = [&](int period) {
      for(int i = 0; i < cfaust::lead_frames; ++i)
        v.lead_mix[i] = float(i % period) - float(period - 1) / 2;
      v.index_lead();
    };
    prepare(64);
    // Every phase has an exact match. Before cljn-faust-gk8, 62 and 63 chose 0.
    for(int phase = 0; phase < 64; ++phase)
    {
      v.line_up(v.lead_mix.data() + phase);
      require(v.lead_pos >= cfaust::match_frames && v.lead_pos % 64 == phase, "wrong periodic alignment");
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
    std::uint32_t seed = 42;
    for(auto &x : v.lead_mix) x = next(seed);
    v.index_lead();
    auto const *p = v.lead_mix.data();
    auto const hash = fingerprint(p, cfaust::lead_frames);
    std::printf("{:seed 42 :lead-hash %u :warmup 1000}\n", hash);
    measure("clock", 0, 100000, [](int i) { return i & 1; });
    // A volatile pointer forces the dispatch control to remain indirect.
    score_fn volatile indirect = &old_likeness;
    for(int n : { 256, 1024 })
    {
      check_scores(indirect, n);
      measure("direct", n, 100000, [&](int i) { return old_likeness(p, p + 1 + (i & 1023), n); });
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
    measure("old-line-up", cfaust::match_frames, 10000, [&](int i) { return old_line_up(v, p + (i % 321) * cfaust::coarse); });
    measure("line-up", cfaust::match_frames, 10000, search);
    measure("index-lead", cfaust::lead_frames, 200, [&](int) { v.index_lead(); return v.coarse_stats[7].var; });
    require(hash == fingerprint(p, cfaust::lead_frames), "lead changed");
    check_alignment();
    compare_searches();
    std::puts("{:baseline :passed}");
  }
}
