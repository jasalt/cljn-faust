// Minimal CLAP host for tests. Renders 48 kHz stereo to a float WAV:
//   clap_host x.clap out.wav FRAMES BLOCK [in:VALUE] [event ...]
// in:VALUE feeds every input sample. Events, in order of frame:
//   on:FRAME:KEY:VELOCITY  off:FRAME:KEY  midi:FRAME:B0:B1:B2
//   param:FRAME:NAME:VALUE
//   state:FRAME            save, and go on in a new plugin that loads it
// Prints the ports and parameters.
#include <clap/clap.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
  union any_event
  {
    clap_event_header_t header;
    clap_event_note_t note;
    clap_event_midi_t midi;
    clap_event_param_value_t param;
  };
  std::vector<any_event> events;
  uint32_t ev_size(clap_input_events_t const *) { return uint32_t(events.size()); }
  clap_event_header_t const *ev_get(clap_input_events_t const *, uint32_t i) { return &events[i].header; }
  bool ev_push(clap_output_events_t const *, clap_event_header_t const *) { return true; }

  clap_host_t const host = { CLAP_VERSION_INIT, nullptr, "clap_host", "cljn-faust", "", "1",
                             [](clap_host_t const *, char const *) -> void const * { return nullptr; },
                             [](clap_host_t const *) {}, [](clap_host_t const *) {}, [](clap_host_t const *) {} };

  [[noreturn]] void die(std::string const &s) { std::fprintf(stderr, "clap_host: %s\n", s.c_str()); std::exit(1); }

  std::vector<std::string> split(std::string const &s)
  {
    std::vector<std::string> r;
    std::istringstream in{ s };
    for(std::string x; std::getline(in, x, ':');) r.push_back(x);
    return r;
  }

  clap_plugin_t const *open(clap_plugin_factory_t const *f)
  {
    auto const *p = f->create_plugin(f, &host, f->get_plugin_descriptor(f, 0)->id);
    if(!p || !p->init(p)) die("create failed");
    return p;
  }
  void start(clap_plugin_t const *p) { if(!p->activate(p, 48000, 1, 4096) || !p->start_processing(p)) die("activate failed"); }
  void close(clap_plugin_t const *p) { p->stop_processing(p); p->deactivate(p); p->destroy(p); }
  template <class T> T const *ext(clap_plugin_t const *p, char const *id) { return static_cast<T const *>(p->get_extension(p, id)); }

  std::string saved;
  size_t read_at;
}

int main(int argc, char **argv)
{
  if(argc < 5) die("usage: clap_host x.clap out.wav frames block [events]");
  void *so = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if(!so) die(dlerror());
  auto const *entry = static_cast<clap_plugin_entry_t const *>(dlsym(so, "clap_entry"));
  if(!entry || !entry->init(argv[1])) die("no clap_entry");
  auto const *factory = static_cast<clap_plugin_factory_t const *>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  auto const *d = factory->get_plugin_descriptor(factory, 0);
  auto const *p = open(factory);
  auto const *params = ext<clap_plugin_params_t>(p, CLAP_EXT_PARAMS);
  auto const *audio = ext<clap_plugin_audio_ports_t>(p, CLAP_EXT_AUDIO_PORTS);
  auto const *notes = ext<clap_plugin_note_ports_t>(p, CLAP_EXT_NOTE_PORTS);
  std::printf("id %s\nname %s\nfeature %s\ninputs %u outputs %u notes %u\n", d->id, d->name, d->features[0],
              audio->count(p, true), audio->count(p, false), notes ? notes->count(p, true) : 0);
  auto show = [&] {
    for(uint32_t i = 0; i < params->count(p); ++i)
    {
      clap_param_info_t info;
      double v = 0;
      params->get_info(p, i, &info);
      params->get_value(p, info.id, &v);
      std::printf("param %s %g %g %g now %g\n", info.name, info.default_value, info.min_value, info.max_value, v);
    }
  };
  show();

  int const frames = std::atoi(argv[3]), block = std::atoi(argv[4]);
  float input = 0;
  struct timed { int at; std::vector<std::string> f; };
  std::vector<timed> script;
  for(int i = 5; i < argc; ++i)
  {
    auto const f = split(argv[i]);
    if(f[0] == "in") input = std::strtof(f.at(1).c_str(), nullptr);
    else script.push_back({ std::atoi(f.at(1).c_str()), f });
  }

  start(p);
  std::vector<float> out;
  size_t next = 0;
  for(int at = 0; at < frames;)
  {
    int n = std::min(block, frames - at);
    events.clear();
    for(; next < script.size() && script[next].at < at + n; ++next)
    {
      auto const &f = script[next].f;
      if(f[0] == "state")
      {
        if(script[next].at > at) { n = script[next].at - at; break; }
        auto const *state = ext<clap_plugin_state_t>(p, CLAP_EXT_STATE);
        clap_ostream_t const os = { nullptr, [](clap_ostream_t const *, void const *b, uint64_t size) {
          size = std::min<uint64_t>(size, 7); // small pieces, which hosts may use
          saved.append(static_cast<char const *>(b), size);
          return int64_t(size);
        } };
        clap_istream_t const is = { nullptr, [](clap_istream_t const *, void *b, uint64_t size) {
          size = std::min<uint64_t>({ size, 5, saved.size() - read_at });
          std::memcpy(b, saved.data() + read_at, size);
          read_at += size;
          return int64_t(size);
        } };
        saved.clear();
        read_at = 0;
        if(!state->save(p, &os)) die("save failed");
        close(p);
        p = open(factory);
        if(!state->load(p, &is)) die("load failed");
        show();
        start(p);
        continue;
      }
      any_event e{};
      uint32_t const time = uint32_t(script[next].at - at);
      if(f[0] == "on" || f[0] == "off")
      {
        e.note.header = { sizeof e.note, time, CLAP_CORE_EVENT_SPACE_ID,
                          uint16_t(f[0] == "on" ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0 };
        e.note.note_id = -1;
        e.note.key = int16_t(std::atoi(f.at(2).c_str()));
        e.note.velocity = f.size() > 3 ? std::atof(f[3].c_str()) : 0;
      }
      else if(f[0] == "midi")
      {
        e.midi.header = { sizeof e.midi, time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0 };
        for(int i = 0; i < 3; ++i) e.midi.data[i] = uint8_t(std::atoi(f.at(2 + i).c_str()));
      }
      else if(f[0] == "param")
      {
        e.param.header = { sizeof e.param, time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
        e.param.note_id = e.param.port_index = e.param.channel = e.param.key = -1;
        e.param.param_id = CLAP_INVALID_ID;
        for(uint32_t i = 0; i < params->count(p); ++i)
        {
          clap_param_info_t info;
          params->get_info(p, i, &info);
          if(f.at(2) == info.name) e.param.param_id = info.id;
        }
        if(e.param.param_id == CLAP_INVALID_ID) die("no parameter " + f[2]);
        e.param.value = std::atof(f.at(3).c_str());
      }
      else die("unknown event " + f[0]);
      events.push_back(e);
    }

    std::vector<float> l(n), r(n), il(n, input), ir(n, input);
    float *op[2] = { l.data(), r.data() }, *ip[2] = { il.data(), ir.data() };
    clap_audio_buffer_t ob{}, ib{};
    ob.data32 = op;
    ib.data32 = ip;
    ob.channel_count = ib.channel_count = 2;
    clap_input_events_t const in = { nullptr, ev_size, ev_get };
    clap_output_events_t const oe = { nullptr, ev_push };
    clap_process_t pr{};
    pr.steady_time = at;
    pr.frames_count = uint32_t(n);
    pr.audio_outputs = &ob;
    pr.audio_outputs_count = 1;
    pr.audio_inputs = &ib;
    pr.audio_inputs_count = audio->count(p, true);
    pr.in_events = &in;
    pr.out_events = &oe;
    if(p->process(p, &pr) == CLAP_PROCESS_ERROR) die("process failed");
    for(int i = 0; i < n; ++i) { out.push_back(l[i]); out.push_back(r[i]); }
    at += n;
  }
  close(p);
  entry->deinit();

  std::ofstream o{ argv[2], std::ios::binary };
  auto put = [&](uint32_t v, int size) { o.write(reinterpret_cast<char const *>(&v), size); };
  uint32_t const bytes = uint32_t(out.size() * 4);
  o << "RIFF"; put(36 + bytes, 4);
  o << "WAVEfmt "; put(16, 4); put(3, 2); put(2, 2); put(48000, 4); put(48000 * 8, 4); put(8, 2); put(32, 2);
  o << "data"; put(bytes, 4);
  o.write(reinterpret_cast<char const *>(out.data()), bytes);
  o.close();
  if(!o) die("can't write");
}
