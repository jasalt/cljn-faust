// Stereo audio engine: a fixed number of slots, mixed together. Each slot plays
// one compiled processor and can swap it while playing.
//
// Adapted from ../jank-synth/native/jank_synth/engine.hpp. Clojure never runs
// on the audio thread, and the audio thread never allocates, frees, locks or
// compiles. The control side hands a slot a new voice through `pending`; the
// audio side crossfades to it and hands the old one back through `retired`.
//
// A swap that arrives during a crossfade waits for it to finish, and the
// newest waiting voice wins. So each slot has at most one voice to retire, and
// if the queue is full it simply stays put until there is room.
#pragma once

#include <cljn_faust/checks.hpp>
#include <cljn_faust/compiler.hpp>
#include <cljn_faust/instrument.hpp>
#include <cljn_faust/recorder.hpp>

#include <portaudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <stdexcept>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace cfaust
{
  constexpr int slot_count = 16;

  inline std::atomic<std::thread::id> audio_thread{};
  inline std::atomic<int> live_voices{ 0 };
  inline std::atomic<int> audio_thread_frees{ 0 }; // must stay 0

  struct code_owner
  {
    code_ref owner; // keeps the machine code alive
  };

  // Lining up a new version with the sound it replaces, in frames. The new one's
  // first `lead_frames` are rendered in advance; it starts at the place in them
  // where the `match_frames` before it look most like what was just heard. The
  // difference is the longest period that can always be lined up: 37.5 Hz at 48 kHz.
  constexpr int match_frames = 1024;
  constexpr int lead_frames = match_frames + 1280;
  constexpr int coarse = 4; // the first search uses sums of this many frames

  // Sum of products, four at a time: that is what makes the search quick, also
  // in the JIT's unoptimised code. n is a multiple of 4.
  using float4 = float __attribute__((vector_size(16)));
  inline float dot(float const *a, float const *b, int n)
  {
    float4 sum{}, x, y;
    for(int i = 0; i < n; i += 4)
    {
      __builtin_memcpy(&x, a + i, sizeof x);
      __builtin_memcpy(&y, b + i, sizeof y);
      sum += x * y;
    }
    return (sum[0] + sum[1]) + (sum[2] + sum[3]);
  }

  // What `likeness` needs to know of each piece by itself.
  struct piece_stats
  {
    float sum{ 0 }, var{ 0 }; // var is n times the variance
    piece_stats() = default;
    piece_stats(float const *p, int n)
    {
      float4 s{}, q{}, x;
      for(int i = 0; i < n; i += 4)
      {
        __builtin_memcpy(&x, p + i, sizeof x);
        s += x;
        q += x * x;
      }
      sum = (s[0] + s[1]) + (s[2] + s[3]);
      var = (q[0] + q[1]) + (q[2] + q[3]) - sum * sum / float(n);
    }
  };

  // How alike two pieces are, -1 to 1, ignoring level and offset.
  inline float likeness(float const *a, piece_stats const &sa, float const *b, piece_stats const &sb, int n)
  {
    float const k = 1.0f / float(n);
    // Too quiet to matter (about -80 dB), or NaN
    if(!(sa.var * k > 1e-8f && sb.var * k > 1e-8f)) return 0;
    return (dot(a, b, n) - sa.sum * sb.sum * k) / std::sqrt(sa.var * sb.var);
  }

  // An instrument playing in a slot. The bases are in this order so that the
  // instances are deleted before their code.
  struct voice : code_owner, instrument
  {
    voice() { ++live_voices; } // silence
    voice(code_ref c, int rate, int notes)
      : code_owner{ c }, instrument{ [&] { return c->instantiate(); }, rate, notes }
    {
      ++live_voices;
    }
    ~voice()
    {
      if(audio_thread.load() == std::this_thread::get_id()) ++audio_thread_frees;
      --live_voices;
    }

    // The start, rendered in advance: per channel, and mixed for `line_up`.
    std::vector<std::vector<float>> lead;
    std::vector<float> lead_mix, lead_coarse;
    std::vector<piece_stats> coarse_stats; // of the piece of lead_coarse at each offset
    int lead_pos{ 0 };

    // On the control thread, before the voice is handed over.
    void render_lead()
    {
      if(poly || players.empty() || !in.empty() || out.empty()) return;
      std::vector<std::vector<float>> l(out.size(), std::vector<float>(lead_frames));
      lead_mix.assign(lead_frames, 0.0f);
      for(int at = 0; at < lead_frames; at += max_block)
      {
        int const n = std::min(max_block, lead_frames - at);
        instrument::compute(n);
        for(size_t c = 0; c < out.size(); ++c) std::copy_n(out[c].data(), n, l[c].data() + at);
        for(int i = 0; i < n; ++i) lead_mix[at + i] = sample(0, i) + sample(1, i);
      }
      index_lead();
      lead = std::move(l);
    }
    // Prepares what `line_up` needs, from lead_mix.
    void index_lead()
    {
      lead_coarse.assign(lead_frames / coarse, 0.0f);
      for(int i = 0; i < lead_frames; ++i) lead_coarse[i / coarse] += lead_mix[i];
      coarse_stats.clear();
      for(int k = 0; k <= (lead_frames - match_frames) / coarse; ++k)
        coarse_stats.emplace_back(lead_coarse.data() + k, match_frames / coarse);
    }
    void drop_lead() { lead.clear(); }

    // Audio side: start where the lead continues `heard`, the last match_frames
    // of output. If nothing in it is alike, start at the beginning.
    void line_up(float const *heard)
    {
      if(lead.empty()) return;
      float sums[match_frames / coarse]{};
      for(int i = 0; i < match_frames; ++i) sums[i / coarse] += heard[i];
      piece_stats const sums_stats(sums, match_frames / coarse), heard_stats(heard, match_frames);
      auto const rough = [&](int k) {
        return likeness(sums, sums_stats, lead_coarse.data() + k, coarse_stats[k], match_frames / coarse);
      };
      int const last = (lead_frames - match_frames) / coarse;
      int near = 1;
      float top = -1;
      for(int k = 1; k < last; ++k)
      {
        float const l = rough(k);
        if(l > top) { top = l; near = k; }
      }
      int at = 0;
      float best = -1;
      auto const look_near = [&](int k) {
        int const from = std::max(0, (k - 1) * coarse), to = std::min(last, k + 1) * coarse;
        for(int i = from; i <= to; ++i)
        {
          float const *p = lead_mix.data() + i;
          float const l = likeness(heard, heard_stats, p, { p, match_frames }, match_frames);
          if(l > best) { best = l; at = i; }
        }
      };
      look_near(near);
      // At either end, only one side can be looked at. So an end that seems better
      // is tried as well, not instead: it may be a tie with a place in between
      // that has the exact match on its other side.
      for(int k : { 0, last })
        if(rough(k) > top) look_near(k);
      lead_pos = best > 0.5f ? at + match_frames : 0;
    }

    void compute(int n)
    {
      int const k = lead.empty() ? 0 : std::min(n, lead_frames - lead_pos);
      if(k <= 0) return instrument::compute(n);
      int const rest = n - k;
      if(rest > 0) instrument::compute(rest);
      for(size_t c = 0; c < out.size(); ++c)
      {
        std::copy_backward(out[c].begin(), out[c].begin() + rest, out[c].begin() + n);
        std::copy_n(lead[c].data() + lead_pos, k, out[c].data());
      }
      lead_pos += k;
    }
  };

  // A loop of notes. Times are in beats.
  struct pattern
  {
    struct note { double at, length; int pitch; float gain; };
    double length{ 1 };
    std::vector<note> notes; // sorted by `at`, all within the length
  };

  template <typename T>
  struct retire_queue // single producer (audio), single consumer (control)
  {
    static constexpr unsigned size = 64;
    T *items[size]{};
    std::atomic<unsigned> head{ 0 }, tail{ 0 };

    [[nodiscard]] bool push(T *v)
    {
      auto const h = head.load(std::memory_order_relaxed);
      if(h - tail.load(std::memory_order_acquire) == size) return false;
      items[h % size] = v;
      head.store(h + 1, std::memory_order_release);
      return true;
    }
    [[nodiscard]] T *pop()
    {
      auto const t = tail.load(std::memory_order_relaxed);
      if(t == head.load(std::memory_order_acquire)) return nullptr;
      T *v = items[t % size];
      tail.store(t + 1, std::memory_order_release);
      return v;
    }
  };

  struct slot
  {
    std::atomic<voice *> pending{ nullptr };
    std::atomic<pattern *> pending_loop{ nullptr };
    std::atomic<bool> drop_notes{ false }; // forget the notes a loop has started

    // Audio side (control side while no driver runs)
    voice *current{ nullptr }, *fading{ nullptr };
    int fade_pos{ 0 }, fade_len{ 0 };
    float heard[match_frames]{}; // the latest output, both sides added; a ring
    int heard_pos{ 0 };
    pattern *loop{ nullptr };
    size_t next_note{ 0 };
    double loop_start{ 0 }; // beat at which the current round of the loop began
    // Notes the loop has started, by pitch. They end on time even if the loop is
    // replaced, and go on in a new voice.
    struct { double end; float gain; bool on; } looped[128]{};
    int looped_count{ 0 };

    // Control side: the last voice handed over, pending or current, so alive
    voice *newest{ nullptr };
    std::vector<note_event> held; // oldest first, replayed into the next voice

    void forget(int pitch)
    {
      held.erase(std::remove_if(held.begin(), held.end(), [&](note_event const &e) { return e.pitch == pitch; }), held.end());
    }

    void end_looped(int pitch)
    {
      if(std::exchange(looped[pitch].on, false)) --looped_count;
    }

    // Ends the looped notes that are due at beat `now`. `slack` is a small part
    // of a frame, so that rounding can't delay a note by a frame.
    void end_notes(double now, double slack)
    {
      bool const heard = current && current->poly;
      bool const drop = drop_notes.exchange(false, std::memory_order_acq_rel);
      if(looped_count > 0)
        for(int p = 0; p < 128; ++p)
          if(looped[p].on && (drop || looped[p].end <= now + slack))
          {
            // With no room for the end of a note, try again in the next block.
            if(!heard || current->timed.push({ note_event::off, p, 0 })) end_looped(p);
            else looped[p].end = now;
          }
    }

    // Starts the looped notes that are due.
    void run_loop(retire_queue<pattern> &retired, double now, double slack)
    {
      bool const heard = current && current->poly;
      if(pending_loop.load(std::memory_order_relaxed) && (!loop || retired.push(loop)))
      {
        loop = pending_loop.exchange(nullptr, std::memory_order_acq_rel);
        // Join in at the place where the loop would be had it always run.
        loop_start = std::floor((now + slack) / loop->length) * loop->length;
        next_note = 0;
        while(next_note < loop->notes.size() && loop_start + loop->notes[next_note].at < now - slack) ++next_note;
        wrap();
      }
      while(loop && !loop->notes.empty() && next_time() <= now + slack)
      {
        pattern::note const &e = loop->notes[next_note++];
        if(heard && current->timed.push({ note_event::on, e.pitch, e.gain }))
        {
          end_looped(e.pitch);
          looped[e.pitch] = { loop_start + e.at + e.length, e.gain, true };
          ++looped_count;
        }
        wrap();
      }
    }
    void wrap()
    {
      if(next_note < loop->notes.size()) return;
      next_note = 0;
      loop_start += loop->length;
    }
    double next_time() const { return loop_start + loop->notes[next_note].at; }

    // The beat of the next thing to do, or `latest` if that is earlier.
    double next_event(double latest) const
    {
      if(loop && !loop->notes.empty()) latest = std::min(latest, next_time());
      if(looped_count > 0)
        for(auto const &l : looped) if(l.on) latest = std::min(latest, l.end);
      return latest;
    }

    // Returns true if a new voice took over. `lined_up` says whether another slot
    // has already lined up a voice in this block: that takes a while (0.2 ms in
    // the JIT), so others wait for the next block.
    bool next_voice(retire_queue<voice> &retired, int fade_frames, bool &lined_up)
    {
      if(fade_pos < fade_len) return false;
      if(lined_up && current && !current->poly && !current->players.empty()) return false;
      if(fading)
      {
        if(!retired.push(fading)) return false;
        fading = nullptr;
      }
      voice *v = pending.exchange(nullptr, std::memory_order_acq_rel);
      if(!v) return false;
      fading = current; // may be null: then this is a fade-in
      current = v;
      if(v->poly)
        for(int p = 0; looped_count > 0 && p < 128; ++p)
          if(looped[p].on) (void)v->timed.push({ note_event::on, p, looped[p].gain }); // its queue is empty and has room for all
      fade_pos = 0;
      fade_len = std::max(1, fade_frames);
      if(fading && fade_len > 1 && !v->lead.empty())
      {
        lined_up = true;
        float last[match_frames];
        std::rotate_copy(heard, heard + heard_pos, heard + match_frames, last);
        v->line_up(last);
      }
      return true;
    }

    // Adds n <= max_block frames of interleaved stereo, with a gain going from
    // g0 to g1. Returns the number of NaN or infinite samples, which are left out.
    int mix_into(float *o, int n, float const *input, float g0, float g1)
    {
      if(!current) return 0;
      bool const mixing = fade_pos < fade_len;
      current->set_input(input, n);
      current->compute(n);
      if(mixing && fading)
      {
        fading->set_input(input, n);
        fading->compute(n);
      }
      int bad = std::exchange(current->bad, 0);
      for(int i = 0; i < n; ++i)
      {
        float const x = fade_pos < fade_len ? float(++fade_pos) / float(fade_len) : 1.0f;
        heard[heard_pos] = 0;
        for(int c = 0; c < 2; ++c, ++o)
        {
          float s = current->sample(c, i) * x;
          if(mixing && fading) s += fading->sample(c, i) * (1.0f - x);
          if(std::isfinite(s)) heard[heard_pos] += s;
          s *= g0 + (g1 - g0) * float(i + 1) / float(n);
          if(std::isfinite(s)) *o += s;
          else ++bad;
        }
        heard_pos = (heard_pos + 1) % match_frames;
      }
      return bad;
    }
  };

  // Where each slot's output goes: 4 bits per slot, holding the slot it feeds,
  // or its own number for the main mix. One word, so that the audio thread never
  // sees half a change. The control side refuses cycles.
  using route_map = std::uint64_t;
  static_assert(slot_count <= 16);
  constexpr int route_of(route_map r, int i) { return int((r >> (4 * i)) & 15); }
  constexpr route_map with_route(route_map r, int i, int to)
  {
    return (r & ~(route_map(15) << (4 * i))) | (route_map(to) << (4 * i));
  }
  constexpr route_map all_to_main()
  {
    route_map r = 0;
    for(int i = 0; i < slot_count; ++i) r = with_route(r, i, i);
    return r;
  }

  enum class driver_kind { none, null, portaudio };

  struct engine
  {
    // Shared
    slot slots[slot_count];
    retire_queue<voice> retired;
    retire_queue<pattern> retired_loops;
    std::atomic<double> tempo{ 120 }; // beats per minute
    std::atomic<double> beat_now{ 0 }; // for reading
    std::atomic<float> gain{ 0.5f };
    static constexpr unsigned scope_size = 8192;
    std::atomic<float> scope[scope_size]{}; // latest output, both sides averaged
    std::atomic<unsigned> scope_head{ 0 };
    std::atomic<route_map> routes{ all_to_main() };
    std::atomic<int> fade_frames{ 960 }; // `fade` at the current sample rate
    std::atomic<long long> blocks{ 0 }, xruns{ 0 }, swaps{ 0 }, max_block_ns{ 0 }, bad_samples{ 0 };

    // Audio side (control side while no driver runs)
    float last_gain{ 0.5f };
    double beat{ 0 };
    float mix[max_block * 2]{};
    float bus[slot_count][max_block * 2]{}; // input of each slot
    route_map used_routes{ all_to_main() };
    unsigned rising{ 0 }; // slots that were just rerouted

    // Control side, guarded by `control`
    std::mutex control;
    driver_kind driver{ driver_kind::none };
    int sr{ 48000 };
    double fade{ 0.02 }, warm_up{ 0 }; // seconds
    std::thread null_thread;
    std::atomic<bool> null_run{ false };
    PaStream *stream{ nullptr };
    std::vector<float> captured;

    ~engine();

    // Runs every slot after the slots that feed it. A rerouted slot fades out on
    // its old route in one block and in on the new one in the next.
    long long mix_slots(int n)
    {
      route_map const wanted = routes.load(std::memory_order_acquire), now = used_routes;
      int sources[slot_count]{};
      for(int i = 0; i < slot_count; ++i)
        if(route_of(now, i) != i) ++sources[route_of(now, i)];
      for(int i = 0; i < slot_count; ++i)
        if(sources[i]) std::fill(bus[i], bus[i] + n * 2, 0.0f);

      long long bad = 0;
      unsigned done = 0;
      for(int left = slot_count; left > 0;)
      {
        int const before = left;
        for(int i = 0; i < slot_count; ++i)
        {
          if((done >> i & 1u) || sources[i]) continue;
          int const to = route_of(now, i);
          bad += slots[i].mix_into(to == i ? mix : bus[to], n, bus[i], (rising >> i & 1u) ? 0.0f : 1.0f,
                                   route_of(wanted, i) == to ? 1.0f : 0.0f);
          if(to != i) --sources[to];
          done |= 1u << i;
          --left;
        }
        if(left == before) break; // a cycle; set_route prevents it
      }
      // A slot that nothing feeds any more must hear silence, not its last block.
      for(int i = 0; i < slot_count; ++i) std::fill(bus[i], bus[i] + n * 2, 0.0f);

      rising = 0;
      for(int i = 0; i < slot_count; ++i)
        if(route_of(wanted, i) != route_of(now, i)) rising |= 1u << i;
      used_routes = wanted;
      return bad;
    }

    // Renders n frames of interleaved stereo.
    void render(float *o, int n)
    {
      auto const t0 = std::chrono::steady_clock::now();
      flush_denormals const ftz;
      float g = last_gain;
      float const target = gain.load(std::memory_order_relaxed);
      float const step = n > 0 ? (target - g) / float(n) : 0.0f;
      int const fade = fade_frames.load(std::memory_order_relaxed);
      long long bad = 0;
      unsigned head = scope_head.load(std::memory_order_relaxed);
      double const per_frame = tempo.load(std::memory_order_relaxed) / (60.0 * sr); // beats
      double const slack = per_frame * 1e-3;
      bool lined_up = false;
      while(n > 0)
      {
        for(slot &s : slots)
        {
          // In this order, so that a new voice gets the notes that start now, but
          // not those that end now.
          s.end_notes(beat, slack);
          if(s.next_voice(retired, fade, lined_up)) swaps.fetch_add(1, std::memory_order_relaxed);
          s.run_loop(retired_loops, beat, slack);
        }
        int m = std::min(n, max_block);
        // End the block where the next looped note starts or ends, so that it is
        // on time to the frame. Not while rerouting: that fades over one block,
        // which mustn't be very short.
        if(!rising && routes.load(std::memory_order_relaxed) == used_routes)
        {
          double next = beat + m * per_frame;
          for(slot const &s : slots) next = s.next_event(next);
          m = std::clamp(int(std::ceil((next - beat - slack) / per_frame)), 1, m);
        }
        std::fill(mix, mix + m * 2, 0.0f);
        bad += mix_slots(m);
        for(int i = 0; i < m; ++i)
        {
          g += step;
          for(int c = 0; c < 2; ++c) *o++ = std::clamp(mix[i * 2 + c] * g, -1.0f, 1.0f);
          scope[(head + unsigned(i)) % scope_size].store((o[-2] + o[-1]) * 0.5f, std::memory_order_relaxed);
        }
        tape.push(o - m * 2, m);
        head += unsigned(m);
        scope_head.store(head, std::memory_order_release);
        beat += m * per_frame;
        n -= m;
      }
      beat_now.store(beat, std::memory_order_relaxed);
      last_gain = target;
      if(bad) bad_samples.fetch_add(bad, std::memory_order_relaxed);
      blocks.fetch_add(1, std::memory_order_relaxed);
      auto const ns = std::chrono::nanoseconds(std::chrono::steady_clock::now() - t0).count();
      if(ns > max_block_ns.load(std::memory_order_relaxed)) max_block_ns.store(ns, std::memory_order_relaxed);
    }

    int collect_locked()
    {
      int n = 0;
      while(voice *v = retired.pop()) { delete v; ++n; }
      while(pattern *p = retired_loops.pop()) delete p;
      return n;
    }

    void stop_locked()
    {
      if(driver == driver_kind::null)
      {
        null_run = false;
        if(null_thread.joinable()) null_thread.join();
      }
      if(driver == driver_kind::portaudio)
      {
        // Stopping goes on after an error: closing also ends a stream that didn't stop.
        auto const report = [](PaError e, char const *what) {
          if(e != paNoError) std::fprintf(stderr, "PortAudio: %s: %s\n", what, Pa_GetErrorText(e));
        };
        report(Pa_StopStream(stream), "stop");
        report(Pa_CloseStream(stream), "close");
        report(Pa_Terminate(), "terminate");
        stream = nullptr;
      }
      driver = driver_kind::none;
      audio_thread.store(std::thread::id{});
      collect_locked();
    }

    void set_fade_locked(double seconds)
    {
      fade = seconds;
      fade_frames.store(std::max(1, int(fade * sr)));
    }

    // Voices made for another sample rate restart at the new one.
    void prepare_locked(int new_sr)
    {
      if(driver != driver_kind::none) throw std::runtime_error("audio is already running");
      if(new_sr <= 0) throw std::runtime_error("sample rate must be positive");
      if(new_sr == sr) return;
      if(tape.on) throw std::runtime_error("the sample rate can't change while recording");
      sr = new_sr;
      set_fade_locked(fade);
      for(slot &s : slots)
        for(voice *v : { s.current, s.fading, s.pending.load() })
          if(v) { v->init(sr); v->drop_lead(); }
    }
  };

  inline engine eng;

  inline engine::~engine()
  {
    std::lock_guard<std::mutex> const l{ control };
    stop_locked();
    for(slot &s : slots)
    {
      delete s.pending.exchange(nullptr);
      delete s.fading;
      delete s.current;
      delete s.pending_loop.exchange(nullptr);
      delete s.loop;
    }
  }

  // ---- control API (any thread but the audio thread) ----------------------------
  // Slots, counts and pitches are long long, as in ClojureNative, until checked.

  inline slot &slot_at(long long i)
  {
    if(i < 0 || i >= slot_count) throw std::runtime_error("no such slot");
    return eng.slots[i];
  }

  inline void set_loop_locked(slot &s, pattern p)
  {
    delete s.pending_loop.exchange(new pattern{ std::move(p) }, std::memory_order_acq_rel);
    eng.collect_locked();
  }

  inline void hand_over(long long i, code_ref c, int notes)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot &s = slot_at(i);
    // Ours until the slot has it: any step before that may throw.
    auto v = c ? std::make_unique<voice>(std::move(c), eng.sr, notes) : std::make_unique<voice>();
    if(notes == 0)
    {
      s.held.clear();
      set_loop_locked(s, {});
      s.drop_notes.store(true, std::memory_order_release);
    }
    for(note_event const &e : s.held) (void)v->notes.push(e); // room for all: one per pitch
    if(s.newest) v->carry_params(*s.newest);
    if(eng.warm_up > 0 && !v->poly && s.newest && !s.newest->players.empty())
    {
      // Run it unheard, on this thread, so that echoes and reverbs are filled.
      flush_denormals const ftz;
      for(int left = int(eng.warm_up * eng.sr); left > 0; left -= max_block) v->compute(std::min(left, max_block));
    }
    if(s.newest && !s.newest->players.empty())
    {
      flush_denormals const ftz;
      v->render_lead();
    }
    s.newest = v.get();
    // A pending voice the audio side never took is still ours to free.
    delete s.pending.exchange(v.release(), std::memory_order_acq_rel);
    eng.collect_locked();
  }
  inline void play_processor(long long i, long long id) { hand_over(i, get_processor(id)->owner, 0); }
  inline void play_notes(long long i, long long id, long long notes)
  {
    if(notes < 1 || notes > 64) throw std::runtime_error("1 to 64 notes can sound at once");
    hand_over(i, get_processor(id)->owner, int(notes));
  }
  inline void play_silence(long long i) { hand_over(i, nullptr, 0); }

  inline int collect() { std::lock_guard<std::mutex> const l{ eng.control }; return eng.collect_locked(); }

  // ---- routes ------------------------------------------------------------------

  // Sends a slot's output to another slot's input, or to the main mix if `to` is
  // the slot itself.
  inline void set_route(long long from_slot, long long to_slot)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot_at(from_slot);
    slot_at(to_slot);
    int const i = int(from_slot), to = int(to_slot);
    route_map const r = eng.routes.load(std::memory_order_relaxed);
    if(to != i)
      for(int at = to;; at = route_of(r, at))
      {
        if(at == i) throw std::runtime_error("this route would feed a sound back into itself");
        if(route_of(r, at) == at) break;
      }
    eng.routes.store(with_route(r, i, to), std::memory_order_release);
  }
  inline int get_route(long long i)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot_at(i);
    return route_of(eng.routes.load(std::memory_order_relaxed), int(i));
  }

  // ---- notes -------------------------------------------------------------------

  inline int to_pitch(long long pitch)
  {
    if(pitch < 0 || pitch > 127) throw std::runtime_error("notes go from 0 to 127");
    return int(pitch);
  }
  inline void send_note(long long i, note_event e)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot &s = slot_at(i);
    if(!s.newest || !s.newest->poly) throw std::runtime_error("this sound isn't played by notes; use play-poly!");
    if(!(e.gain >= 0 && e.gain <= 1)) throw std::runtime_error("gain goes from 0 to 1");
    if(!s.newest->notes.push(e)) throw std::runtime_error("too many notes waiting; is audio running?");
    if(e.kind == note_event::all_off)
    {
      s.held.clear();
      s.drop_notes.store(true, std::memory_order_release);
    }
    else s.forget(e.pitch);
    if(e.kind == note_event::on) s.held.push_back(e);
  }
  inline void note_on(long long i, long long pitch, double gain) { send_note(i, { note_event::on, to_pitch(pitch), float(gain) }); }
  inline void note_off(long long i, long long pitch) { send_note(i, { note_event::off, to_pitch(pitch), 0 }); }
  inline void notes_off(long long i) { send_note(i, { note_event::all_off, 0, 0 }); }
  inline int sounding_notes(long long i)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    voice *v = slot_at(i).newest;
    return v ? v->sounding.load(std::memory_order_relaxed) : 0;
  }

  // ---- loops -------------------------------------------------------------------

  // engine/normalize-loop validates and orders notes. Guard the clock and
  // the audio thread's fixed-size pitch array even for direct native callers.
  inline pattern new_pattern(double length)
  {
    if(!(length >= 0.0625 && length <= 4096)) throw std::runtime_error("invalid pattern length");
    pattern p;
    p.length = length;
    return p;
  }
  inline void add_note(pattern &p, double at, double length, long long pitch, double gain)
  {
    if(pitch < 0 || pitch >= 128 || p.notes.size() >= 4096) throw std::runtime_error("invalid pattern note");
    p.notes.push_back({ at, length, int(pitch), float(gain) });
  }
  inline void set_loop(long long i, pattern &p)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot &s = slot_at(i);
    if(!s.newest || !s.newest->poly) throw std::runtime_error("this sound isn't played by notes; use play-poly!");
    set_loop_locked(s, p);
  }
  inline void set_tempo(double bpm)
  {
    if(!(bpm >= 1 && bpm <= 1000)) throw std::runtime_error("tempo must be 1 to 1000 beats per minute");
    eng.tempo.store(bpm);
  }

  // ---- parameters of a slot's newest voice -----------------------------------------

  inline std::vector<param *> newest_params(long long slot, std::string const &name)
  {
    voice *v = slot_at(slot).newest;
    if(!v) throw std::runtime_error("nothing is playing");
    return v->find_params(name);
  }
  struct param_change { std::string name; double value; };
  using param_changes = std::vector<param_change>;
  inline void add_change(param_changes &changes, std::string const &name, double v) { changes.push_back({ name, v }); }

  // Makes all the changes, in order, or throws and makes none. Values are clamped
  // to the parameter's range; `changes` then holds the ones used. The audio thread
  // may still hear the first of them a block before the last.
  inline void set_params(long long slot, param_changes &changes)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    std::vector<std::vector<param *>> found;
    for(auto const &c : changes)
    {
      found.push_back(newest_params(slot, c.name));
      if(!std::isfinite(c.value)) throw std::runtime_error("the value of \"" + c.name + "\" must be finite");
    }
    for(size_t i = 0; i < changes.size(); ++i)
    {
      float const v = float(changes[i].value);
      for(auto *p : found[i]) changes[i].value = p->set(v);
    }
  }
  // All parameters at one moment, so that a swap can't mix two sounds.
  struct param_info
  {
    std::string path;
    double value, initial, minimum, maximum, step;
  };
  using param_list = std::vector<param_info>;
  inline param_list list_params(long long slot)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    voice *v = slot_at(slot).newest;
    param_list r;
    if(v)
      for(param const *p : v->shared_params())
        r.push_back({ p->path, p->value.load(std::memory_order_relaxed), p->init, p->lo, p->hi, p->step });
    return r;
  }

  inline void set_gain(double g)
  {
    if(!std::isfinite(g) || g < 0) throw std::runtime_error("gain must be a non-negative number");
    eng.gain.store(float(g));
  }
  inline void set_fade_ms(double ms)
  {
    if(!(ms >= 0 && ms <= 60000)) throw std::runtime_error("fade must be 0 to 60000 ms");
    std::lock_guard<std::mutex> const l{ eng.control };
    eng.set_fade_locked(ms * 0.001);
  }

  inline void set_warm_up_ms(double ms)
  {
    if(!(ms >= 0 && ms <= 10000)) throw std::runtime_error("warm-up must be 0 to 10000 ms");
    std::lock_guard<std::mutex> const l{ eng.control };
    eng.warm_up = ms * 0.001;
  }

  inline void start_null(long long rate, long long block)
  {
    int const sr = to_int(rate, "the sample rate"), frames = to_int(block, "the block size");
    std::lock_guard<std::mutex> const l{ eng.control };
    if(frames <= 0) throw std::runtime_error("block size must be positive");
    eng.prepare_locked(sr);
    eng.null_run = true;
    eng.null_thread = std::thread{ [sr, frames] {
      audio_thread.store(std::this_thread::get_id());
      std::vector<float> buf(size_t(frames) * 2);
      auto const period = std::chrono::nanoseconds(static_cast<long long>(1e9 * frames / sr));
      auto next = std::chrono::steady_clock::now() + period;
      while(eng.null_run.load(std::memory_order_relaxed))
      {
        eng.render(buf.data(), frames);
        // Like a sound card: a block finished after its deadline is an xrun.
        auto const now = std::chrono::steady_clock::now();
        if(now > next) { eng.xruns.fetch_add(1, std::memory_order_relaxed); next = now; }
        std::this_thread::sleep_until(next);
        next += period;
      }
    } };
    eng.driver = driver_kind::null;
  }

  inline int pa_callback(void const *, void *out, unsigned long frames, PaStreamCallbackTimeInfo const *,
                         PaStreamCallbackFlags flags, void *)
  {
    audio_thread.store(std::this_thread::get_id(), std::memory_order_relaxed);
    if(flags & (paOutputUnderflow | paOutputOverflow)) eng.xruns.fetch_add(1, std::memory_order_relaxed);
    eng.render(static_cast<float *>(out), int(frames));
    return paContinue;
  }

  inline void start_portaudio(long long rate, long long block)
  {
    int const sr = to_int(rate, "the sample rate"), frames = to_int(block, "the block size");
    if(frames < 0) throw std::runtime_error("block size must not be negative");
    std::lock_guard<std::mutex> const l{ eng.control };
    eng.prepare_locked(sr);
    PaError e = Pa_Initialize();
    if(e != paNoError) throw std::runtime_error(std::string("PortAudio: ") + Pa_GetErrorText(e));
    e = Pa_OpenDefaultStream(&eng.stream, 0, 2, paFloat32, sr, static_cast<unsigned long>(frames), pa_callback, nullptr);
    if(e == paNoError && (e = Pa_StartStream(eng.stream)) != paNoError) (void)Pa_CloseStream(eng.stream);
    if(e != paNoError)
    {
      // The first error is the one to report, so later ones are ignored.
      std::string const message = std::string("PortAudio: ") + Pa_GetErrorText(e);
      eng.stream = nullptr;
      (void)Pa_Terminate();
      throw std::runtime_error(message);
    }
    eng.driver = driver_kind::portaudio;
  }

  inline void stop_audio() { std::lock_guard<std::mutex> const l{ eng.control }; eng.stop_locked(); }

  // Renders through the engine without a driver, in blocks of `block` frames.
  inline void capture_locked(long long frame_count, long long block_size)
  {
    int const frames = to_int(frame_count, "the frame count"), block = to_int(block_size, "the block size");
    if(eng.driver != driver_kind::none) throw std::runtime_error("audio is already running");
    if(frames < 0 || block <= 0) throw std::runtime_error("bad frame count or block size");
    eng.captured.assign(size_t(frames) * 2, 0.0f);
    for(int off = 0, n; off < frames; off += n)
    {
      n = std::min(block, frames - off);
      eng.render(eng.captured.data() + size_t(off) * 2, n);
    }
    eng.collect_locked();
  }
  inline void capture(long long frames, long long block)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    capture_locked(frames, block);
  }
  // The same, returning the samples: left, then right. The mix holds no NaN.
  inline std::vector<std::vector<float>> capture_channels(long long frames, long long block)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    capture_locked(frames, block);
    std::vector<std::vector<float>> r(2, std::vector<float>(size_t(frames)));
    for(size_t i = 0; i < eng.captured.size(); ++i) r[i % 2][i / 2] = eng.captured[i];
    return r;
  }

  // ---- recording ---------------------------------------------------------------

  inline void start_recording(std::string const &path)
  {
    refuse_nul(path, "the path");
    std::lock_guard<std::mutex> const r{ tape.control };
    std::lock_guard<std::mutex> const l{ eng.control };
    tape.start(path, eng.sr);
  }
  struct recording
  {
    std::string path;
    long long frames, dropped;
    int rate;
  };
  // Waits until the file is complete. Everything returned is about that file,
  // even if another thread starts the next recording at once.
  [[nodiscard]] inline recording stop_recording()
  {
    std::lock_guard<std::mutex> const r{ tape.control };
    if(!tape.writer.joinable()) throw std::runtime_error("not recording");
    tape.finish_writer();
    if(tape.failed) throw std::runtime_error("writing " + tape.path + " failed; is the disk full?");
    return { tape.path, static_cast<long long>(tape.bytes / 8), tape.dropped.load(), tape.rate };
  }

  // The latest n samples of the output, oldest first. Never waits for audio.
  using samples = std::vector<float>;
  inline samples scope(long long count)
  {
    if(count < 0 || count > int(engine::scope_size) / 2) throw std::runtime_error("the scope holds 4096 samples");
    int const n = int(count);
    unsigned const from = eng.scope_head.load(std::memory_order_acquire) - unsigned(n);
    samples r(static_cast<size_t>(n));
    for(int i = 0; i < n; ++i) r[size_t(i)] = eng.scope[(from + unsigned(i)) % engine::scope_size].load(std::memory_order_relaxed);
    return r;
  }

  inline void reset_stats()
  {
    for(auto *c : { &eng.blocks, &eng.xruns, &eng.swaps, &eng.bad_samples, &eng.max_block_ns }) c->store(0);
  }
}
