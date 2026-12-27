// Stereo audio engine that swaps compiled processors while playing.
//
// Adapted from ../jank-synth/native/jank_synth/engine.hpp. Clojure never runs
// on the audio thread, and the audio thread never allocates, frees, locks or
// compiles. The control side hands over a voice through `pending`; the audio
// side crossfades to it and hands the old one back through `retired`.
//
// A swap that arrives during a crossfade waits for it to finish, and the
// newest waiting voice wins. So at most one voice needs retiring at a time,
// and if the queue is full it simply stays put until there is room.
#pragma once

#include <cljn_faust/compiler.hpp>

#include <portaudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace cfaust
{
  constexpr int max_block = 256;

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

  // One playing instance of a processor, with its buffers. Without a processor
  // it is silence.
  struct voice
  {
    processor_ref owner; // keeps the machine code alive
    ::dsp *instance{ nullptr };
    std::vector<std::vector<float>> in, out;
    std::vector<float *> ip, op;
    std::vector<std::unique_ptr<param>> params;

    voice(processor_ref p, int sr) : owner{ std::move(p) }
    {
      if(owner)
      {
        instance = owner->llvm ? static_cast<::dsp *>(owner->llvm->createDSPInstance())
                               : owner->interp->createDSPInstance();
        instance->init(sr);
        in.assign(instance->getNumInputs(), std::vector<float>(max_block));
        out.assign(instance->getNumOutputs(), std::vector<float>(max_block));
        for(auto &v : in) ip.push_back(v.data());
        for(auto &v : out) op.push_back(v.data());
        param_collector ui;
        instance->buildUserInterface(&ui);
        params = std::move(ui.params);
      }
      ++live_voices;
    }
    voice(voice const &) = delete;
    voice &operator=(voice const &) = delete;

    ~voice()
    {
      if(audio_thread.load() == std::this_thread::get_id()) ++audio_thread_frees;
      delete instance; // before `owner` releases the factory
      --live_voices;
    }

    void compute(int n)
    {
      if(!instance) return;
      for(auto &p : params) *p->zone = p->value.load(std::memory_order_relaxed);
      instance->compute(n, ip.data(), op.data());
    }

    // Values the user has set keep going; the others take the new defaults.
    void carry_params(voice const &old)
    {
      for(auto &p : params)
        for(auto const &q : old.params)
          if(q->touched && q->path == p->path) p->set(q->value.load(std::memory_order_relaxed));
    }

    // Parameters with this path, or else with this label. Several may share a
    // path; a label that means different paths is an error.
    std::vector<param *> find_params(std::string const &name) const
    {
      std::vector<param *> r;
      for(auto &p : params) if(p->path == name) r.push_back(p.get());
      if(!r.empty()) return r;
      for(auto &p : params) if(p->label == name) r.push_back(p.get());
      std::string known;
      if(r.empty())
      {
        for(auto &p : params) known += (known.empty() ? "" : ", ") + p->path;
        throw std::runtime_error("no parameter named \"" + name + "\"; there " + (known.empty() ? "are none" : "is: " + known));
      }
      for(auto *p : r)
        if(p->path != r[0]->path)
          throw std::runtime_error("parameter \"" + name + "\" is ambiguous: " + r[0]->path + " or " + p->path);
      return r;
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

  enum class driver_kind { none, null, portaudio };

  struct engine
  {
    // Shared
    std::atomic<voice *> pending{ nullptr };
    retire_queue retired;
    std::atomic<float> gain{ 0.5f };
    std::atomic<int> fade_frames{ 960 };
    std::atomic<long long> blocks{ 0 }, xruns{ 0 }, swaps{ 0 }, max_block_ns{ 0 }, bad_samples{ 0 };

    // Audio side (control side while no driver runs)
    voice *current{ nullptr }, *fading{ nullptr };
    int fade_pos{ 0 }, fade_len{ 0 };
    float last_gain{ 0.5f };

    // Control side, guarded by `control`
    voice *newest{ nullptr }; // last one handed over: pending or current, so alive
    std::mutex control;
    driver_kind driver{ driver_kind::none };
    int sr{ 48000 };
    std::thread null_thread;
    std::atomic<bool> null_run{ false };
    PaStream *stream{ nullptr };
    std::vector<float> captured;

    ~engine();

    void next_voice()
    {
      if(fade_pos < fade_len) return;
      if(fading)
      {
        if(!retired.push(fading)) return;
        fading = nullptr;
      }
      if(voice *v = pending.exchange(nullptr, std::memory_order_acq_rel))
      {
        fading = current; // may be null: then this is a fade-in
        current = v;
        fade_pos = 0;
        fade_len = std::max(1, fade_frames.load(std::memory_order_relaxed));
        swaps.fetch_add(1, std::memory_order_relaxed);
      }
    }

    // Renders n frames of interleaved stereo.
    void render(float *o, int n)
    {
      auto const t0 = std::chrono::steady_clock::now();
      flush_denormals const ftz;
      int const total = n;
      float g = last_gain;
      float const target = gain.load(std::memory_order_relaxed);
      float const step = total > 0 ? (target - g) / float(total) : 0.0f;
      long long bad = 0;
      while(n > 0)
      {
        next_voice();
        int const m = std::min(n, max_block);
        bool const mixing = fade_pos < fade_len;
        if(current) current->compute(m);
        if(mixing && fading) fading->compute(m);
        for(int i = 0; i < m; ++i)
        {
          g += step;
          float const x = fade_pos < fade_len ? float(++fade_pos) / float(fade_len) : 1.0f;
          for(int c = 0; c < 2; ++c)
          {
            float s = current ? current->sample(c, i) * x : 0.0f;
            if(mixing && fading) s += fading->sample(c, i) * (1.0f - x);
            s *= g;
            if(!std::isfinite(s)) { s = 0.0f; ++bad; }
            *o++ = std::clamp(s, -1.0f, 1.0f);
          }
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
      for(voice *v : { current, fading, pending.load() })
        if(v && v->instance) v->instance->init(sr);
    }
  };

  inline engine eng;

  inline engine::~engine()
  {
    std::lock_guard<std::mutex> const l{ control };
    stop_locked();
    delete pending.exchange(nullptr);
    delete fading;
    delete current;
  }

  // ---- control API (any thread but the audio thread) ----------------------------

  inline void hand_over(processor_ref p)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    voice *v = new voice{ std::move(p), eng.sr };
    if(eng.newest) v->carry_params(*eng.newest);
    eng.newest = v;
    // A pending voice the audio side never took is still ours to free.
    delete eng.pending.exchange(v, std::memory_order_acq_rel);
    eng.collect_locked();
  }
  inline void play_processor(long long id) { hand_over(get_processor(id)); }
  inline void play_silence() { hand_over(nullptr); }

  inline int collect() { std::lock_guard<std::mutex> const l{ eng.control }; return eng.collect_locked(); }

  // ---- parameters of the newest voice ---------------------------------------------

  inline std::vector<param *> newest_params(std::string const &name)
  {
    if(!eng.newest) throw std::runtime_error("nothing is playing");
    return eng.newest->find_params(name);
  }
  inline void check_param(std::string const &name)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    newest_params(name);
  }
  // Clamps to the parameter's range and returns the value used.
  inline double set_param(std::string const &name, double v)
  {
    if(!std::isfinite(v)) throw std::runtime_error("parameter values must be finite");
    std::lock_guard<std::mutex> const l{ eng.control };
    double used = v;
    for(auto *p : newest_params(name)) used = p->set(float(v));
    return used;
  }
  inline int param_count()
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    return eng.newest ? int(eng.newest->params.size()) : 0;
  }
  inline param const &param_at(int i) // caller holds `control`
  {
    if(!eng.newest || i < 0 || size_t(i) >= eng.newest->params.size()) throw std::runtime_error("no such parameter");
    return *eng.newest->params[i];
  }
  inline std::string param_path(int i) { std::lock_guard<std::mutex> const l{ eng.control }; return param_at(i).path; }
  // field: 0 value, 1 default, 2 lowest, 3 highest, 4 step
  inline double param_number(int i, int field)
  {
    std::lock_guard<std::mutex> const l{ eng.control };
    param const &p = param_at(i);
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
