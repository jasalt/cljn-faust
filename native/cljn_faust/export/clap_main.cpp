// The CLAP side of an exported plugin. The exporter defines plugin_name,
// plugin_id and note_count (0: no notes) before it, and CLJN_FAUST_GUI and
// clap_gui.hpp for a plugin with a window. Adapted from ../jank-synth.
#include <clap/clap.h>

#include <cstdio>
#include <cstring>
#include <mutex>

namespace
{
  using cfaust::guarded;

  struct plugin
  {
    // Parameters that the host sees: one per path. Values live here, because the
    // instrument only exists while the plugin is active.
    struct knob
    {
      clap_id id;
      std::string path;
      float init, lo, hi, step;
      std::atomic<float> value;
    };

    clap_plugin_t clap{};
    clap_host_t const *host{};
    std::vector<std::unique_ptr<knob>> knobs;
    std::vector<std::pair<cfaust::param *, knob *>> links;
    std::unique_ptr<cfaust::instrument> sound;
    int inputs{ 0 };
#ifdef CLJN_FAUST_GUI
    cfaust_gui::plugin_window gui; // main thread, except gui.edits
#endif

    // Tells the host about changes made in the window.
    void send_edits([[maybe_unused]] clap_output_events_t const *out)
    {
#ifdef CLJN_FAUST_GUI
      gui.edits.send(out);
#endif
    }

    static std::unique_ptr<cfaust::instrument> make(int rate)
    {
      // Faust fills tables shared by all instances in init.
      static std::mutex m;
      std::lock_guard<std::mutex> const l{ m };
      return std::make_unique<cfaust::instrument>([] { return new mydsp; }, rate, note_count);
    }

    plugin()
    {
      auto const i = make(48000);
      inputs = int(i->in.size());
      for(auto const *p : i->shared_params())
      {
        if(find(p->path)) continue;
        // Ids come from the path, so that they survive edits to the synth.
        clap_id id = 2166136261u;
        for(unsigned char const c : p->path) id = (id ^ c) * 16777619u;
        while(id == CLAP_INVALID_ID || find(id)) ++id;
        knobs.push_back(std::unique_ptr<knob>{ new knob{ id, p->path, p->init, p->lo, p->hi, p->step, { p->init } } });
      }
#ifdef CLJN_FAUST_GUI
      for(auto const &k : knobs) gui.ids.push_back(k->id);
      gui.controls = [this] {
        std::vector<cfaust_gui::control> r;
        for(auto const &k : knobs) r.push_back({ k->path, k->value.load(std::memory_order_relaxed), k->init, k->lo, k->hi, k->step });
        return r;
      };
      gui.set = [this](clap_id id, double v) {
        knob *const k = find(id);
        if(!k) return v;
        set(*k, v);
        return double(k->value.load(std::memory_order_relaxed));
      };
#endif
    }

    knob *find(clap_id id) const
    {
      for(auto &k : knobs) if(k->id == id) return k.get();
      return nullptr;
    }
    knob *find(std::string const &path) const
    {
      for(auto &k : knobs) if(k->path == path) return k.get();
      return nullptr;
    }
    static void set(knob &k, double v)
    {
      if(std::isfinite(v)) k.value.store(std::clamp(float(v), k.lo, k.hi), std::memory_order_relaxed);
    }

    [[nodiscard]] bool activate(double rate)
    {
      links.clear();
      sound.reset();
      if(!(rate >= 1 && rate <= 10000000)) return false;
      auto next = make(int(rate));
      for(auto const &p : next->params)
        if(knob *k = find(p->path)) links.push_back({ p.get(), k });
      sound = std::move(next);
      return true;
    }

    void note(cfaust::note_event::kind_t kind, int key, double gain)
    {
      if(!sound || !note_count) return;
      if(key < 0) kind = cfaust::note_event::all_off;
      if(key > 127) return;
      // More than fit in the queue within one block are dropped.
      (void)sound->notes.push({ kind, key, float(std::clamp(gain, 0.0, 1.0)) });
    }

    void event(clap_event_header_t const *h)
    {
      using e = cfaust::note_event;
      if(h->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
      switch(h->type)
      {
        case CLAP_EVENT_NOTE_ON:
        {
          auto const *n = reinterpret_cast<clap_event_note_t const *>(h);
          note(n->velocity > 0 ? e::on : e::off, n->key, n->velocity);
          break;
        }
        case CLAP_EVENT_NOTE_OFF:
        case CLAP_EVENT_NOTE_CHOKE:
          note(e::off, reinterpret_cast<clap_event_note_t const *>(h)->key, 0);
          break;
        case CLAP_EVENT_MIDI:
        {
          auto const *d = reinterpret_cast<clap_event_midi_t const *>(h)->data;
          int const status = d[0] & 0xF0;
          if(status == 0x90 && d[2] > 0) note(e::on, d[1], d[2] / 127.0);
          else if(status == 0x80 || status == 0x90) note(e::off, d[1], 0);
          else if(status == 0xB0 && (d[1] == 120 || d[1] == 123)) note(e::all_off, 0, 0);
          break;
        }
        case CLAP_EVENT_PARAM_VALUE:
        {
          auto const *p = reinterpret_cast<clap_event_param_value_t const *>(h);
          if(knob *k = find(p->param_id)) set(*k, p->value);
          break;
        }
        default: break;
      }
    }

    void render(clap_process_t const *pr, uint32_t from, uint32_t to)
    {
      auto const &o = pr->audio_outputs[0];
      clap_audio_buffer_t const *i = pr->audio_inputs_count > 0 ? &pr->audio_inputs[0] : nullptr;
      while(from < to)
      {
        int const n = int(std::min<uint32_t>(cfaust::max_block, to - from));
        for(size_t c = 0; c < sound->in.size(); ++c)
        {
          float const *src = i && i->data32 && c < i->channel_count ? i->data32[c] : nullptr;
          if(src) std::copy(src + from, src + from + n, sound->in[c].begin());
          else std::fill(sound->in[c].begin(), sound->in[c].begin() + n, 0.0f);
        }
        for(auto const &l : links) l.first->value.store(l.second->value.load(std::memory_order_relaxed), std::memory_order_relaxed);
        sound->compute(n);
        for(uint32_t c = 0; c < o.channel_count; ++c)
          for(int k = 0; k < n; ++k)
          {
            float const s = c < 2 ? sound->sample(int(c), k) : 0.0f;
            o.data32[c][from + k] = std::isfinite(s) ? s : 0.0f;
          }
        from += uint32_t(n);
      }
    }

    clap_process_status process(clap_process_t const *pr)
    {
      if(!sound || pr->audio_outputs_count < 1 || !pr->audio_outputs[0].data32) return CLAP_PROCESS_ERROR;
      cfaust::flush_denormals const ftz;
      send_edits(pr->out_events);
      uint32_t const events = pr->in_events ? pr->in_events->size(pr->in_events) : 0;
      uint32_t at = 0;
      for(uint32_t k = 0; k < events; ++k)
      {
        auto const *h = pr->in_events->get(pr->in_events, k);
        uint32_t const t = std::min(h->time, pr->frames_count);
        if(t > at)
        {
          render(pr, at, t);
          at = t;
        }
        event(h);
      }
      render(pr, at, pr->frames_count);
      return CLAP_PROCESS_CONTINUE;
    }

    // Stops all notes at once and clears echoes.
    void reset()
    {
      if(!sound) return;
      while(sound->notes.peek()) sound->notes.drop();
      for(auto &p : sound->players)
      {
        p.instance->instanceClear();
        p.state = cfaust::player::idle;
        p.waiting = false;
        p.fade = 0;
      }
    }
  };

  plugin *self(clap_plugin_t const *c) { return static_cast<plugin *>(c->plugin_data); }

  // ---- ports ----

  uint32_t audio_count(clap_plugin_t const *c, bool input) { return !input || self(c)->inputs > 0 ? 1 : 0; }
  bool audio_get(clap_plugin_t const *c, uint32_t index, bool input, clap_audio_port_info_t *i)
  {
    if(index >= audio_count(c, input)) return false;
    i->id = input ? 1 : 0;
    std::snprintf(i->name, sizeof i->name, "%s", input ? "in" : "out");
    i->flags = CLAP_AUDIO_PORT_IS_MAIN;
    i->channel_count = 2;
    i->port_type = CLAP_PORT_STEREO;
    i->in_place_pair = CLAP_INVALID_ID;
    return true;
  }
  clap_plugin_audio_ports_t const audio_ports = { audio_count, audio_get };

  uint32_t note_ports_count(clap_plugin_t const *, bool input) { return input && note_count > 0 ? 1 : 0; }
  bool note_ports_get(clap_plugin_t const *c, uint32_t index, bool input, clap_note_port_info_t *i)
  {
    if(index >= note_ports_count(c, input)) return false;
    i->id = 0;
    i->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    i->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(i->name, sizeof i->name, "notes");
    return true;
  }
  clap_plugin_note_ports_t const note_ports = { note_ports_count, note_ports_get };

  // ---- parameters ----

  uint32_t params_count(clap_plugin_t const *c) { return uint32_t(self(c)->knobs.size()); }
  bool params_info(clap_plugin_t const *c, uint32_t index, clap_param_info_t *i)
  {
    if(index >= params_count(c)) return false;
    auto const &k = *self(c)->knobs[index];
    return guarded(false, [&] {
      std::memset(i, 0, sizeof *i);
      i->id = k.id;
      i->flags = CLAP_PARAM_IS_AUTOMATABLE;
      auto const slash = k.path.rfind('/');
      std::snprintf(i->name, sizeof i->name, "%s", k.path.c_str() + (slash == std::string::npos ? 0 : slash + 1));
      std::snprintf(i->module, sizeof i->module, "%s", slash == std::string::npos ? "" : k.path.substr(0, slash).c_str());
      i->min_value = k.lo;
      i->max_value = k.hi;
      i->default_value = k.init;
      return true;
    });
  }
  bool params_value(clap_plugin_t const *c, clap_id id, double *v)
  {
    auto const *k = self(c)->find(id);
    if(k) *v = k->value.load(std::memory_order_relaxed);
    return k;
  }
  bool params_to_text(clap_plugin_t const *c, clap_id id, double v, char *out, uint32_t size)
  {
    if(!self(c)->find(id)) return false;
    std::snprintf(out, size, "%.6g", v);
    return true;
  }
  bool params_from_text(clap_plugin_t const *c, clap_id id, char const *text, double *v)
  {
    if(!self(c)->find(id)) return false;
    char *end = nullptr;
    *v = std::strtod(text, &end);
    return end != text;
  }
  void params_flush(clap_plugin_t const *c, clap_input_events_t const *in, clap_output_events_t const *out)
  {
    self(c)->send_edits(out);
    for(uint32_t k = 0, n = in ? in->size(in) : 0; k < n; ++k)
      if(in->get(in, k)->type == CLAP_EVENT_PARAM_VALUE) self(c)->event(in->get(in, k));
  }
  clap_plugin_params_t const params_ext = { params_count, params_info, params_value,
                                            params_to_text, params_from_text, params_flush };

  // ---- state: a header, then "float-bits path" lines, independent of locale ----

  char const state_head[] = "cljn-faust-state 1\n";

  bool save(plugin const &p, clap_ostream_t const *s)
  {
    std::string text = state_head;
    for(auto const &k : p.knobs)
    {
      float const v = k->value.load(std::memory_order_relaxed);
      uint32_t bits;
      std::memcpy(&bits, &v, 4);
      text += std::to_string(bits) + " " + k->path + "\n";
    }
    for(size_t at = 0; at < text.size();)
    {
      int64_t const w = s->write(s, text.data() + at, text.size() - at);
      if(w <= 0) return false;
      at += size_t(w);
    }
    return true;
  }

  bool load(plugin const &p, clap_istream_t const *s)
  {
    std::string text;
    char chunk[512];
    int64_t got;
    while((got = s->read(s, chunk, sizeof chunk)) > 0)
    {
      text.append(chunk, size_t(got));
      if(text.size() > (1u << 20)) return false;
    }
    size_t at = sizeof state_head - 1;
    if(got < 0 || text.compare(0, at, state_head) != 0) return false;
    while(at < text.size())
    {
      size_t const end = std::min(text.find('\n', at), text.size());
      uint32_t bits = 0;
      size_t i = at;
      for(; i < end && text[i] >= '0' && text[i] <= '9'; ++i) bits = bits * 10 + uint32_t(text[i] - '0');
      if(i == at || i >= end || text[i] != ' ') return false;
      float v;
      std::memcpy(&v, &bits, 4);
      if(auto *k = p.find(text.substr(i + 1, end - i - 1))) plugin::set(*k, v);
      at = end + 1;
    }
    auto const *host = p.host;
    if(auto const *hp = static_cast<clap_host_params_t const *>(host->get_extension(host, CLAP_EXT_PARAMS)))
      hp->rescan(host, CLAP_PARAM_RESCAN_VALUES);
    return true;
  }
  clap_plugin_state_t const state_ext = {
    [](clap_plugin_t const *c, clap_ostream_t const *s) { return guarded(false, [&] { return save(*self(c), s); }); },
    [](clap_plugin_t const *c, clap_istream_t const *s) { return guarded(false, [&] { return load(*self(c), s); }); }
  };

  // ---- plugin, factory, entry ----

  void const *get_extension(clap_plugin_t const *, char const *id)
  {
    if(!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &audio_ports;
    if(!std::strcmp(id, CLAP_EXT_NOTE_PORTS) && note_count > 0) return &note_ports;
    if(!std::strcmp(id, CLAP_EXT_PARAMS)) return &params_ext;
    if(!std::strcmp(id, CLAP_EXT_STATE)) return &state_ext;
#ifdef CLJN_FAUST_GUI
    if(!std::strcmp(id, CLAP_EXT_GUI)) return &cfaust_gui::gui_ext;
    if(!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &cfaust_gui::timer_ext;
#endif
    return nullptr;
  }

  char const *const instrument_features[] = { CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                              CLAP_PLUGIN_FEATURE_STEREO, nullptr };
  char const *const effect_features[] = { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_STEREO, nullptr };
  clap_plugin_descriptor_t const descriptor
    = { CLAP_VERSION_INIT, plugin_id, plugin_name, "cljn-faust", "", "", "", "1.0.0", "Made by cljn-faust",
        plugin_is_effect ? effect_features : instrument_features };

  uint32_t factory_count(clap_plugin_factory_t const *) { return 1; }
  clap_plugin_descriptor_t const *factory_descriptor(clap_plugin_factory_t const *, uint32_t i)
  {
    return i == 0 ? &descriptor : nullptr;
  }
  clap_plugin_t const *factory_create(clap_plugin_factory_t const *, clap_host_t const *host, char const *id)
  {
    if(std::strcmp(id, plugin_id)) return nullptr;
    return guarded<clap_plugin_t const *>(nullptr, [&] {
      auto *p = new plugin;
      p->host = host;
      p->clap = { &descriptor, p,
                  [](clap_plugin_t const *c) {
#ifdef CLJN_FAUST_GUI
                    return guarded(false, [&] { self(c)->gui.init(self(c)->host, plugin_name); return true; });
#else
                    return c != nullptr;
#endif
                  },
                  [](clap_plugin_t const *c) {
#ifdef CLJN_FAUST_GUI
                    guarded([&] { self(c)->gui.close(); });
#endif
                    delete self(c);
                  },
                  [](clap_plugin_t const *c, double rate, uint32_t, uint32_t) {
                    return guarded(false, [&] { return self(c)->activate(rate); });
                  },
                  [](clap_plugin_t const *c) { self(c)->links.clear(); self(c)->sound.reset(); },
                  [](clap_plugin_t const *) { return true; },
                  [](clap_plugin_t const *) {},
                  [](clap_plugin_t const *c) { self(c)->reset(); },
                  [](clap_plugin_t const *c, clap_process_t const *pr) {
                    return guarded<clap_process_status>(CLAP_PROCESS_ERROR, [&] { return self(c)->process(pr); });
                  },
                  get_extension,
                  [](clap_plugin_t const *) {} };
      return &p->clap;
    });
  }
  clap_plugin_factory_t const factory = { factory_count, factory_descriptor, factory_create };
}

#ifdef CLJN_FAUST_GUI
cfaust_gui::plugin_window &cfaust_gui::window_of(clap_plugin_t const *c) { return self(c)->gui; }
#endif

extern "C" CLAP_EXPORT clap_plugin_entry_t const clap_entry
  = { CLAP_VERSION_INIT, [](char const *) { return true; }, [] {},
      [](char const *id) -> void const * { return std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? nullptr : &factory; } };
