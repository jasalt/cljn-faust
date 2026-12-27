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

#include <cljn_faust/compiler.hpp>

#include <portaudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <stdexcept>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace cfaust
{
  constexpr int max_block = 256;
  constexpr int slot_count = 16;

  // Flushes denormals to zero for the current scope: decaying filters and
  // reverbs otherwise get very slow near silence.
  struct flush_denormals
  {
#if defined(__SSE__)
    unsigned const saved{ _mm_getcsr() };
    flush_denormals() { _mm_setcsr(saved | 0x8040); }
    ~flush_denormals() { _mm_setcsr(saved); }
#elif defined(__aarch64__)
    unsigned long saved;
    flush_denormals()
    {
      asm volatile("mrs %0, fpcr" : "=r"(saved));
      asm volatile("msr fpcr, %0" : : "r"(saved | (1ul << 24)));
    }
    ~flush_denormals() { asm volatile("msr fpcr, %0" : : "r"(saved)); }
#endif
  };

  inline std::atomic<std::thread::id> audio_thread{};
  inline std::atomic<int> live_voices{ 0 };
  inline std::atomic<int> audio_thread_frees{ 0 }; // must stay 0

  struct note_event
  {
    enum kind_t { on, off, all_off } kind;
    int pitch;
    float gain;
  };

  struct note_queue // single producer (control, under its lock), single consumer (audio)
  {
    static constexpr unsigned size = 256;
    note_event items[size]{};
    std::atomic<unsigned> head{ 0 }, tail{ 0 };

    bool push(note_event e)
    {
      auto const h = head.load(std::memory_order_relaxed);
      if(h - tail.load(std::memory_order_acquire) == size) return false;
      items[h % size] = e;
      head.store(h + 1, std::memory_order_release);
      return true;
    }
    note_event const *peek() const
    {
      auto const t = tail.load(std::memory_order_relaxed);
      return t == head.load(std::memory_order_acquire) ? nullptr : &items[t % size];
    }
    void drop() { tail.store(tail.load(std::memory_order_relaxed) + 1, std::memory_order_release); }
  };

  // What sets a parameter when a sound is played by notes.
  enum class role { shared, freq, note, gate, gain };
  inline role role_of(std::string const &label)
  {
    return label == "freq" ? role::freq : label == "note" ? role::note : label == "gate" ? role::gate
         : label == "gain" ? role::gain : role::shared;
  }

  // One instance. All fields but the first two are for notes.
  struct player
  {
    ::dsp *instance{ nullptr };
    std::vector<float *> zones; // same order as voice::params

    enum state_t { idle, held, released } state{ idle };
    int pitch{ 0 };
    float gain{ 0 };
    long long started{ 0 };     // order of note starts
    bool fresh{ false };        // started in this block
    bool cut{ false };          // was still sounding when the note started
    int quiet{ 0 };             // frames of silence since release
  };

  // A processor playing in a slot, with its buffers: one instance, or one per
  // note. Without a processor it is silence.
  struct voice
  {
    static constexpr int cut_frames = 64;          // fade of a stolen note
    static constexpr float silence = 0.00003162f;  // -90 dB

    code_ref owner; // keeps the machine code alive
    std::vector<player> players;
    bool poly{ false };
    int sr;
    std::vector<std::vector<float>> in, out, one;
    std::vector<float *> ip, op, onep, tail, in_tail;
    std::vector<std::unique_ptr<param>> params;
    std::vector<role> roles;
    note_queue notes;
    long long starts{ 0 };
    int bad{ 0 };                    // NaN or infinite samples left out; reset by the reader
    std::atomic<int> sounding{ 0 };  // notes held or fading

    // notes == 0: one instance that always plays.
    voice(code_ref c, int rate, int note_count) : owner{ std::move(c) }, poly{ note_count > 0 }, sr{ rate }
    {
      if(owner)
      {
        players.resize(std::max(1, note_count));
        try
        {
          for(player &p : players)
          {
            p.instance = owner->instantiate();
            p.instance->init(sr);
            param_collector ui;
            p.instance->buildUserInterface(&ui);
            for(auto &q : ui.params) p.zones.push_back(q->zone);
            if(params.empty()) params = std::move(ui.params);
          }
          for(auto &p : params) roles.push_back(poly ? role_of(p->label) : role::shared);
          if(poly && (!has(role::gate) || !(has(role::freq) || has(role::note))))
            throw std::runtime_error("playing notes needs a gate parameter, and freq or note");
        }
        catch(...)
        {
          for(player &p : players) delete p.instance;
          throw;
        }
        ::dsp *d = players[0].instance;
        in.assign(d->getNumInputs(), std::vector<float>(max_block));
        out.assign(d->getNumOutputs(), std::vector<float>(max_block));
        if(poly) one = out;
        for(auto &v : in) ip.push_back(v.data());
        for(auto &v : out) op.push_back(v.data());
        for(auto &v : one) onep.push_back(v.data());
        tail.resize(one.size());
        in_tail.resize(in.size());
      }
      ++live_voices;
    }
    voice(voice const &) = delete;
    voice &operator=(voice const &) = delete;

    ~voice()
    {
      if(audio_thread.load() == std::this_thread::get_id()) ++audio_thread_frees;
      for(player &p : players) delete p.instance; // before `owner` releases the factory
      --live_voices;
    }

    bool has(role r) const { return std::find(roles.begin(), roles.end(), r) != roles.end(); }

    void init(int rate)
    {
      sr = rate;
      for(player &p : players) p.instance->init(sr);
    }

    void write_zones(player &p, float gate)
    {
      for(size_t i = 0; i < params.size(); ++i)
      {
        float v = 0;
        switch(roles[i])
        {
          case role::shared: v = params[i]->value.load(std::memory_order_relaxed); break;
          case role::freq: v = 440.0f * std::exp2((float(p.pitch) - 69.0f) / 12.0f); break;
          case role::note: v = float(p.pitch); break;
          case role::gate: v = gate; break;
          case role::gain: v = p.gain; break;
        }
        *p.zones[i] = v;
      }
    }

    // Idle first, then the oldest released, then the oldest held.
    player &choose()
    {
      player *best = &players[0];
      auto rank = [](player const &p) { return p.state == player::idle ? 0 : p.state == player::released ? 1 : 2; };
      for(player &p : players)
        if(rank(p) < rank(*best) || (rank(p) == rank(*best) && p.started < best->started)) best = &p;
      return *best;
    }

    void release(player &p) { p.state = player::released; p.quiet = 0; }

    void read_notes()
    {
      for(player &p : players) p.fresh = false;
      while(note_event const *e = notes.peek())
      {
        bool wait = false;
        if(e->kind != note_event::on)
        {
          // A note must sound for at least one block, or its gate is never seen.
          for(player &p : players)
            if(p.state == player::held && p.fresh && (e->kind == note_event::all_off || p.pitch == e->pitch)) wait = true;
          if(wait) return;
        }
        for(player &p : players)
          if(p.state == player::held && (e->kind == note_event::all_off || p.pitch == e->pitch)) release(p);
        if(e->kind == note_event::on)
        {
          player &p = choose();
          p.cut = p.cut || p.state != player::idle;
          p.state = player::held;
          p.pitch = e->pitch;
          p.gain = e->gain;
          p.started = ++starts;
          p.fresh = true;
        }
        notes.drop();
      }
    }

    void add_note(player &p, int n)
    {
      int from = 0;
      if(p.fresh)
      {
        if(p.cut)
        {
          // Fade the stolen note out. Its zones still hold the old values.
          from = std::min(n, cut_frames);
          p.instance->compute(from, ip.data(), onep.data());
          for(size_t c = 0; c < one.size(); ++c)
            for(int i = 0; i < from; ++i) add(c, i, one[c][i] * (1.0f - float(i + 1) / float(from)));
          p.cut = false;
        }
        p.instance->instanceClear(); // every note starts from the same state
      }
      write_zones(p, p.state == player::held ? 1.0f : 0.0f);
      if(from == n) return;
      for(size_t c = 0; c < one.size(); ++c) tail[c] = one[c].data() + from;
      for(size_t c = 0; c < in.size(); ++c) in_tail[c] = in[c].data() + from;
      p.instance->compute(n - from, in_tail.data(), tail.data());
      float peak = 0;
      for(size_t c = 0; c < one.size(); ++c)
        for(int i = from; i < n; ++i)
        {
          add(c, i, one[c][i]);
          peak = std::max(peak, std::fabs(one[c][i]));
        }
      if(p.state != player::released) return;
      p.quiet = peak < silence ? p.quiet + n : 0;
      if(p.quiet >= sr / 10) p.state = player::idle;
    }

    void add(size_t c, int i, float s)
    {
      if(std::isfinite(s)) out[c][i] += s;
      else ++bad;
    }

    void compute(int n)
    {
      if(!owner) return;
      if(!poly)
      {
        write_zones(players[0], 0);
        players[0].instance->compute(n, ip.data(), op.data());
        return;
      }
      read_notes();
      for(auto &v : out) std::fill(v.begin(), v.begin() + n, 0.0f);
      int count = 0;
      for(player &p : players)
      {
        if(p.state == player::idle) continue;
        add_note(p, n);
        ++count;
      }
      sounding.store(count, std::memory_order_relaxed);
    }

    // Values the user has set keep going; the others take the new defaults.
    void carry_params(voice const &old)
    {
      for(auto &p : params)
        for(auto const &q : old.params)
          if(q->touched && q->path == p->path) p->set(q->value.load(std::memory_order_relaxed));
    }

    // The parameters that notes don't set.
    std::vector<param const *> shared_params() const
    {
      std::vector<param const *> r;
      for(size_t i = 0; i < params.size(); ++i) if(roles[i] == role::shared) r.push_back(params[i].get());
      return r;
    }

    // Parameters with this path, or else with this label. Several may share a
    // path; a label that means different paths is an error.
    std::vector<param *> find_params(std::string const &name) const
    {
      std::vector<param *> r;
      if(poly && role_of(name) != role::shared && has(role_of(name)))
        throw std::runtime_error("parameter \"" + name + "\" is set by each note; use note-on!");
      for(size_t i = 0; i < params.size(); ++i)
        if(roles[i] == role::shared && params[i]->path == name) r.push_back(params[i].get());
      if(!r.empty()) return r;
      for(size_t i = 0; i < params.size(); ++i)
        if(roles[i] == role::shared && params[i]->label == name) r.push_back(params[i].get());
      std::string known;
      if(r.empty())
      {
        for(auto *p : shared_params()) known += (known.empty() ? "" : ", ") + p->path;
        throw std::runtime_error("no parameter named \"" + name + "\"; there " + (known.empty() ? "are none" : "is: " + known));
      }
      for(auto *p : r)
        if(p->path != r[0]->path)
          throw std::runtime_error("parameter \"" + name + "\" is ambiguous: " + r[0]->path + " or " + p->path);
      return r;
    }

    // Interleaved stereo; inputs beyond the second stay silent.
    void set_input(float const *stereo, int n)
    {
      for(size_t c = 0; c < in.size() && c < 2; ++c)
        for(int i = 0; i < n; ++i) in[c][i] = stereo[i * 2 + c];
    }

    // Mono goes to both sides; channels beyond the second are dropped.
    float sample(int channel, int i) const
    {
      if(out.empty()) return 0.0f;
      return out[out.size() > 1 ? channel : 0][i];
    }
  };

  struct retire_queue // single producer (audio), single consumer (control)
  {
    static constexpr unsigned size = 64;
    voice *items[size]{};
    std::atomic<unsigned> head{ 0 }, tail{ 0 };

    bool push(voice *v)
    {
      auto const h = head.load(std::memory_order_relaxed);
      if(h - tail.load(std::memory_order_acquire) == size) return false;
      items[h % size] = v;
      head.store(h + 1, std::memory_order_release);
      return true;
    }
    voice *pop()
    {
      auto const t = tail.load(std::memory_order_relaxed);
      if(t == head.load(std::memory_order_acquire)) return nullptr;
      voice *v = items[t % size];
      tail.store(t + 1, std::memory_order_release);
      return v;
    }
  };

  struct slot
  {
    std::atomic<voice *> pending{ nullptr };

    // Audio side (control side while no driver runs)
    voice *current{ nullptr }, *fading{ nullptr };
    int fade_pos{ 0 }, fade_len{ 0 };

    // Control side: the last voice handed over, pending or current, so alive
    voice *newest{ nullptr };
    std::vector<note_event> held; // oldest first, replayed into the next voice

    void forget(int pitch)
    {
      held.erase(std::remove_if(held.begin(), held.end(), [&](note_event const &e) { return e.pitch == pitch; }), held.end());
    }

    // Returns true if a new voice took over.
    bool next_voice(retire_queue &retired, int fade_frames)
    {
      if(fade_pos < fade_len) return false;
      if(fading)
      {
        if(!retired.push(fading)) return false;
        fading = nullptr;
      }
      voice *v = pending.exchange(nullptr, std::memory_order_acq_rel);
      if(!v) return false;
      fading = current; // may be null: then this is a fade-in
      current = v;
      fade_pos = 0;
      fade_len = std::max(1, fade_frames);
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
        for(int c = 0; c < 2; ++c, ++o)
        {
          float s = current->sample(c, i) * x;
          if(mixing && fading) s += fading->sample(c, i) * (1.0f - x);
          s *= g0 + (g1 - g0) * float(i + 1) / float(n);
          if(std::isfinite(s)) *o += s;
          else ++bad;
        }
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
    retire_queue retired;
    std::atomic<float> gain{ 0.5f };
    std::atomic<route_map> routes{ all_to_main() };
    std::atomic<int> fade_frames{ 960 };
    std::atomic<long long> blocks{ 0 }, xruns{ 0 }, swaps{ 0 }, max_block_ns{ 0 }, bad_samples{ 0 };

    // Audio side (control side while no driver runs)
    float last_gain{ 0.5f };
    float mix[max_block * 2]{};
    float bus[slot_count][max_block * 2]{}; // input of each slot
    route_map used_routes{ all_to_main() };
    unsigned rising{ 0 }; // slots that were just rerouted

    // Control side, guarded by `control`
    std::mutex control;
    driver_kind driver{ driver_kind::none };
    int sr{ 48000 };
    std::thread null_thread;
    std::atomic<bool> null_run{ false };
    PaStream *stream{ nullptr };
    std::vector<float> captured;

    ~engine();

    // Runs every slot after the slots that feed it. A rerouted slot fades out on
    // its old route in one block and in on the new one in the next.
    long long mix_slots(int n, int fade)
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
          if(slots[i].next_voice(retired, fade)) swaps.fetch_add(1, std::memory_order_relaxed);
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
      while(n > 0)
      {
        int const m = std::min(n, max_block);
        std::fill(mix, mix + m * 2, 0.0f);
        bad += mix_slots(m, fade);
        for(int i = 0; i < m; ++i)
        {
          g += step;
          for(int c = 0; c < 2; ++c) *o++ = std::clamp(mix[i * 2 + c] * g, -1.0f, 1.0f);
        }
        n -= m;
      }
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
        Pa_StopStream(stream);
        Pa_CloseStream(stream);
        Pa_Terminate();
        stream = nullptr;
      }
      driver = driver_kind::none;
      audio_thread.store(std::thread::id{});
      collect_locked();
    }

    // Voices made for another sample rate restart at the new one.
    void prepare_locked(int new_sr)
    {
      if(driver != driver_kind::none) throw std::runtime_error("audio is already running");
      if(new_sr <= 0) throw std::runtime_error("sample rate must be positive");
      if(new_sr == sr) return;
      sr = new_sr;
      for(slot &s : slots)
        for(voice *v : { s.current, s.fading, s.pending.load() })
          if(v) v->init(sr);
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
    }
  }

  // ---- control API (any thread but the audio thread) ----------------------------

  inline slot &slot_at(int i)
  {
    if(i < 0 || i >= slot_count) throw std::runtime_error("no such slot");
    return eng.slots[i];
  }
  inline int slots() { return slot_count; }

  inline void hand_over(int i, code_ref c, int notes)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot &s = slot_at(i);
    voice *v = new voice{ std::move(c), eng.sr, notes };
    if(notes == 0) s.held.clear();
    for(note_event const &e : s.held) v->notes.push(e);
    if(s.newest) v->carry_params(*s.newest);
    s.newest = v;
    // A pending voice the audio side never took is still ours to free.
    delete s.pending.exchange(v, std::memory_order_acq_rel);
    eng.collect_locked();
  }
  inline void play_processor(int i, long long id) { hand_over(i, get_processor(id)->owner, 0); }
  inline void play_notes(int i, long long id, int notes)
  {
    if(notes < 1 || notes > 64) throw std::runtime_error("1 to 64 notes can sound at once");
    hand_over(i, get_processor(id)->owner, notes);
  }
  inline void play_silence(int i) { hand_over(i, nullptr, 0); }

  inline int collect() { std::lock_guard<std::mutex> const l{ eng.control }; return eng.collect_locked(); }

  // ---- routes ------------------------------------------------------------------

  // Sends a slot's output to another slot's input, or to the main mix if `to` is
  // the slot itself.
  inline void set_route(int i, int to)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot_at(i);
    slot_at(to);
    route_map const r = eng.routes.load(std::memory_order_relaxed);
    if(to != i)
      for(int at = to;; at = route_of(r, at))
      {
        if(at == i) throw std::runtime_error("this route would feed a sound back into itself");
        if(route_of(r, at) == at) break;
      }
    eng.routes.store(with_route(r, i, to), std::memory_order_release);
  }
  inline int get_route(int i)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot_at(i);
    return route_of(eng.routes.load(std::memory_order_relaxed), i);
  }

  // ---- notes -------------------------------------------------------------------

  inline void send_note(int i, note_event e)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    slot &s = slot_at(i);
    if(!s.newest || !s.newest->poly) throw std::runtime_error("this sound isn't played by notes; use play-poly!");
    if(e.kind != note_event::all_off && (e.pitch < 0 || e.pitch > 127)) throw std::runtime_error("notes go from 0 to 127");
    if(!(e.gain >= 0 && e.gain <= 1)) throw std::runtime_error("gain goes from 0 to 1");
    if(!s.newest->notes.push(e)) throw std::runtime_error("too many notes waiting; is audio running?");
    if(e.kind == note_event::all_off) s.held.clear();
    else s.forget(e.pitch);
    if(e.kind == note_event::on) s.held.push_back(e);
  }
  inline void note_on(int i, int pitch, double gain) { send_note(i, { note_event::on, pitch, float(gain) }); }
  inline void note_off(int i, int pitch) { send_note(i, { note_event::off, pitch, 0 }); }
  inline void notes_off(int i) { send_note(i, { note_event::all_off, 0, 0 }); }
  inline int sounding_notes(int i)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    voice *v = slot_at(i).newest;
    return v ? v->sounding.load(std::memory_order_relaxed) : 0;
  }

  // ---- parameters of a slot's newest voice -----------------------------------------

  inline std::vector<param *> newest_params(int slot, std::string const &name)
  {
    voice *v = slot_at(slot).newest;
    if(!v) throw std::runtime_error("nothing is playing");
    return v->find_params(name);
  }
  inline void check_param(int slot, std::string const &name)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    newest_params(slot, name);
  }
  // Clamps to the parameter's range and returns the value used.
  inline double set_param(int slot, std::string const &name, double v)
  {
    if(!std::isfinite(v)) throw std::runtime_error("parameter values must be finite");
    std::lock_guard<std::mutex> const l{ eng.control };
    double used = v;
    for(auto *p : newest_params(slot, name)) used = p->set(float(v));
    return used;
  }
  inline int param_count(int slot)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    voice *v = slot_at(slot).newest;
    return v ? int(v->shared_params().size()) : 0;
  }
  inline param const &param_at(int slot, int i) // caller holds `control`
  {
    voice *v = slot_at(slot).newest;
    auto const ps = v ? v->shared_params() : std::vector<param const *>{};
    if(i < 0 || size_t(i) >= ps.size()) throw std::runtime_error("no such parameter");
    return *ps[i];
  }
  inline std::string param_path(int slot, int i) { std::lock_guard<std::mutex> const l{ eng.control }; return param_at(slot, i).path; }
  // field: 0 value, 1 default, 2 lowest, 3 highest, 4 step
  inline double param_number(int slot, int i, int field)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    param const &p = param_at(slot, i);
    switch(field)
    {
      case 0: return p.value.load(std::memory_order_relaxed);
      case 1: return p.init;
      case 2: return p.lo;
      case 3: return p.hi;
      default: return p.step;
    }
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
    eng.fade_frames.store(std::max(1, int(ms * 0.001 * eng.sr)));
  }

  inline void start_null(int sr, int frames)
  {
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

  inline void start_portaudio(int sr, int frames)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    eng.prepare_locked(sr);
    PaError e = Pa_Initialize();
    if(e != paNoError) throw std::runtime_error(std::string("PortAudio: ") + Pa_GetErrorText(e));
    e = Pa_OpenDefaultStream(&eng.stream, 0, 2, paFloat32, sr, frames, pa_callback, nullptr);
    if(e == paNoError && (e = Pa_StartStream(eng.stream)) != paNoError) Pa_CloseStream(eng.stream);
    if(e != paNoError)
    {
      eng.stream = nullptr;
      Pa_Terminate();
      throw std::runtime_error(std::string("PortAudio: ") + Pa_GetErrorText(e));
    }
    eng.driver = driver_kind::portaudio;
  }

  inline void stop_audio() { std::lock_guard<std::mutex> const l{ eng.control }; eng.stop_locked(); }

  // Renders through the engine without a driver, in blocks of `block` frames.
  // Read the result with captured_at.
  inline void capture(int frames, int block)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    if(eng.driver != driver_kind::none) throw std::runtime_error("audio is already running");
    if(frames < 0 || block <= 0) throw std::runtime_error("bad frame count or block size");
    eng.captured.assign(size_t(frames) * 2, 0.0f);
    for(int off = 0; off < frames; off += block)
      eng.render(eng.captured.data() + size_t(off) * 2, std::min(block, frames - off));
    eng.collect_locked();
  }
  inline double captured_at(int channel, int frame)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    if(channel < 0 || channel > 1 || frame < 0 || size_t(frame) * 2 >= eng.captured.size())
      throw std::runtime_error("sample index out of range");
    return eng.captured[size_t(frame) * 2 + channel];
  }

  inline long long stat_blocks() { return eng.blocks.load(); }
  inline long long stat_xruns() { return eng.xruns.load(); }
  inline long long stat_swaps() { return eng.swaps.load(); }
  inline long long stat_bad_samples() { return eng.bad_samples.load(); }
  inline double stat_max_block_ms() { return double(eng.max_block_ns.load()) * 1e-6; }
  inline int stat_live_voices() { return live_voices.load(); }
  inline int stat_audio_thread_frees() { return audio_thread_frees.load(); }
  inline void reset_stats()
  {
    for(auto *c : { &eng.blocks, &eng.xruns, &eng.swaps, &eng.bad_samples, &eng.max_block_ns }) c->store(0);
  }
}
