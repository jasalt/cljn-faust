// Parameters, notes and buffers of one sound. The live engine and exported
// plugins share this file, so that they play alike: exports contain its text
// (see export.hpp). Use only the standard library and Faust's dsp class here.
#pragma once

#include <cljn_faust/params.hpp>

#include <faust/dsp/dsp.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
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
    std::vector<float *> zones; // same order as instrument::params

    enum state_t { idle, held, released } state{ idle };
    int pitch{ 0 };
    float gain{ 0 };
    long long started{ 0 };     // order of note starts
    bool fresh{ false };        // hasn't sounded for a block yet
    bool waiting{ false };      // the instance still has to start the note
    int fade{ 0 };              // frames left of the note it replaces
    int quiet{ 0 };             // frames of silence since release
  };

  // A sound with its buffers: one instance that always plays, or one per note.
  // Without instances it is silence.
  struct instrument
  {
    static constexpr int cut_frames = 64;          // fade of a stolen note
    static constexpr float silence = 0.00003162f;  // -90 dB

    std::vector<player> players;
    bool poly{ false };
    int sr{ 48000 };
    std::vector<std::vector<float>> in, out, one;
    std::vector<float *> ip, op, onep, tail, in_tail;
    std::vector<std::unique_ptr<param>> params;
    std::vector<role> roles;
    note_queue notes;                // from the control side
    note_queue timed;                // from the audio thread itself, for loops
    long long starts{ 0 };
    int bad{ 0 };                    // NaN or infinite samples left out; reset by the reader
    std::atomic<int> sounding{ 0 };  // notes held or fading

    instrument() = default;

    // notes == 0: one instance that always plays.
    instrument(std::function<::dsp *()> const &make, int rate, int notes) : poly{ notes > 0 }, sr{ rate }
    {
      players.resize(std::max(1, notes));
      try
      {
        for(player &p : players)
        {
          p.instance = make();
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
    instrument(instrument const &) = delete;
    instrument &operator=(instrument const &) = delete;
    ~instrument() { for(player &p : players) delete p.instance; }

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
      for(player &p : players) p.fresh = p.waiting;
      read_notes(timed);
      read_notes(notes);
    }

    void read_notes(note_queue &from)
    {
      while(note_event const *e = from.peek())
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
          if(!p.waiting) p.fade = p.state == player::idle ? 0 : cut_frames;
          p.waiting = true;
          p.state = player::held;
          p.pitch = e->pitch;
          p.gain = e->gain;
          p.started = ++starts;
          p.fresh = true;
        }
        from.drop();
      }
    }

    void add_note(player &p, int n)
    {
      int from = 0;
      if(p.waiting)
      {
        if(p.fade > 0)
        {
          // Fade the stolen note out, over several blocks if they are short. Its
          // zones still hold the old values.
          from = std::min(n, p.fade);
          p.instance->compute(from, ip.data(), onep.data());
          for(size_t c = 0; c < one.size(); ++c)
            for(int i = 0; i < from; ++i) add(c, i, one[c][i] * float(p.fade - i - 1) / float(cut_frames));
          p.fade -= from;
          if(from == n) return;
        }
        p.instance->instanceClear(); // every note starts from the same state
        p.waiting = false;
      }
      write_zones(p, p.state == player::held ? 1.0f : 0.0f);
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
      if(players.empty()) return;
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
    void carry_params(instrument const &old)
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
}
