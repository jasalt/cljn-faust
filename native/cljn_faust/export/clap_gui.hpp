// The window of an exported plugin. X11, embedded in the host's window and driven
// by the host's timer, so all of it runs on the host's main thread. Adapted from
// ../planet-synth.
#pragma once

#include <cljn_faust/export/guarded.hpp>
#include <cljn_faust/gui/panel.hpp>
#include <cljn_faust/gui/window.hpp>

#include <clap/clap.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

namespace cfaust_gui
{
  struct queued
  {
    clap_id id;
    edit what;
    double value;
  };

  // Edits on their way from the window to the host, which takes them in process()
  // or flush(). CLAP never runs those two at once.
  class edit_queue
  {
  public:
    void push(queued e)
    {
      unsigned const w = written.load(std::memory_order_relaxed), used = w - taken.load(std::memory_order_acquire);
      // Values may be skipped if the host never asks; begin and end have a reserve.
      if(used >= (e.what == edit::value ? size - 64 : size)) return;
      ring[w % size] = e;
      written.store(w + 1, std::memory_order_release);
    }
    void send(clap_output_events_t const *out)
    {
      if(!out) return;
      for(unsigned t; (t = taken.load(std::memory_order_relaxed)) != written.load(std::memory_order_acquire);)
      {
        queued const &e = ring[t % size];
        bool sent;
        if(e.what == edit::value)
        {
          clap_event_param_value_t v{};
          v.header = { sizeof v, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
          v.param_id = e.id;
          v.note_id = v.port_index = v.channel = v.key = -1;
          v.value = e.value;
          sent = out->try_push(out, &v.header);
        }
        else
        {
          clap_event_param_gesture_t g{};
          g.header = { sizeof g, 0, CLAP_CORE_EVENT_SPACE_ID,
                       uint16_t(e.what == edit::begin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END), 0 };
          g.param_id = e.id;
          sent = out->try_push(out, &g.header);
        }
        if(!sent) return; // try again next time
        taken.store(t + 1, std::memory_order_release);
      }
    }

  private:
    static constexpr unsigned size = 1024;
    queued ring[size]{};
    std::atomic<unsigned> written{ 0 }, taken{ 0 };
  };

  // What a plugin with a window adds to one without. `controls` reads the
  // parameters, in the order of `ids`; `set` changes one and returns its new value.
  struct plugin_window
  {
    char const *name{ "" };
    clap_host_t const *host{};
    clap_host_timer_support_t const *timers{};
    clap_host_params_t const *params{};
    std::vector<clap_id> ids;
    std::function<std::vector<control>()> controls;
    std::function<double(clap_id, double)> set;
    edit_queue edits;
    window w;
    int width{ 0 }, height{ 0 };
    clap_id timer{ CLAP_INVALID_ID };
    clap_id held{ CLAP_INVALID_ID }; // between begin and end

    void init(clap_host_t const *h, char const *plugin)
    {
      name = plugin;
      host = h;
      timers = static_cast<clap_host_timer_support_t const *>(h->get_extension(h, CLAP_EXT_TIMER_SUPPORT));
      params = static_cast<clap_host_params_t const *>(h->get_extension(h, CLAP_EXT_PARAMS));
      int const n = int(ids.size()), columns = std::clamp(n, 4, 8);
      width = int(float(columns) * cell_width) + 16;
      height = std::clamp(int(float((n + columns - 1) / columns) * cell_height) + 40, 160, 700);
      w.draw = [this] { draw(); };
    }
    void report(clap_id id, edit what, double v)
    {
      if(what == edit::value) v = set(id, v);
      held = what == edit::end ? CLAP_INVALID_ID : id;
      edits.push({ id, what, v });
      if(params && params->request_flush) params->request_flush(host);
    }
    void draw()
    {
      begin_page();
      auto const all = controls();
      draw_controls(all, [&](control const &c, edit what, double v) { report(ids[std::size_t(&c - all.data())], what, v); });
      end_page();
    }
    [[nodiscard]] bool attach(std::uintptr_t parent)
    {
      close();
      if(!w.open(name, width, height, parent))
      {
        std::fprintf(stderr, "%s: no window: %s\n", name, w.error.c_str());
        return false;
      }
      if(timers->register_timer(host, 16, &timer)) return true;
      timer = CLAP_INVALID_ID;
      w.close();
      return false;
    }
    void close()
    {
      if(timer != CLAP_INVALID_ID) timers->unregister_timer(host, timer);
      timer = CLAP_INVALID_ID;
      w.close();
      if(held != CLAP_INVALID_ID) report(held, edit::end, 0);
    }
  };

  plugin_window &window_of(clap_plugin_t const *c); // in clap_main.cpp

  // Doesn't look at the host's timers: Qtractor asks through a temporary host
  // that has none.
  inline bool gui_supported(clap_plugin_t const *, char const *api, bool floating)
  {
    return !floating && !std::strcmp(api, CLAP_WINDOW_API_X11);
  }
  inline bool gui_adjust(clap_plugin_t const *, uint32_t *w, uint32_t *h)
  {
    *w = std::clamp(*w, uint32_t(window::min_width), 4096u);
    *h = std::clamp(*h, uint32_t(window::min_height), 4096u);
    return true;
  }
  inline clap_plugin_gui_t const gui_ext = {
    gui_supported,
    [](clap_plugin_t const *, char const **api, bool *floating) {
      *api = CLAP_WINDOW_API_X11;
      *floating = false;
      return true;
    },
    // set_parent opens the window
    [](clap_plugin_t const *c, char const *api, bool floating) {
      return window_of(c).timers && gui_supported(c, api, floating);
    },
    [](clap_plugin_t const *c) { cfaust::guarded([&] { window_of(c).close(); }); },
    [](clap_plugin_t const *, double) { return false; },
    [](clap_plugin_t const *c, uint32_t *w, uint32_t *h) {
      *w = uint32_t(window_of(c).width);
      *h = uint32_t(window_of(c).height);
      return true;
    },
    [](clap_plugin_t const *) { return true; },
    [](clap_plugin_t const *, clap_gui_resize_hints_t *h) {
      *h = { true, true, false, 0, 0 };
      return true;
    },
    gui_adjust,
    [](clap_plugin_t const *c, uint32_t w, uint32_t h) {
      gui_adjust(c, &w, &h);
      auto &p = window_of(c);
      p.width = int(w);
      p.height = int(h);
      p.w.resize(p.width, p.height);
      return true;
    },
    [](clap_plugin_t const *c, clap_window_t const *parent) { return cfaust::guarded(false, [&] { return window_of(c).attach(parent->x11); }); },
    [](clap_plugin_t const *, clap_window_t const *) { return false; },
    [](clap_plugin_t const *, char const *) {},
    [](clap_plugin_t const *c) {
      window_of(c).w.show();
      return window_of(c).w.is_open();
    },
    [](clap_plugin_t const *c) {
      window_of(c).w.hide();
      return true;
    }
  };
  inline clap_plugin_timer_support_t const timer_ext = { [](clap_plugin_t const *c, clap_id id) {
    auto &p = window_of(c);
    if(id == p.timer) p.w.update(0);
  } };
}
