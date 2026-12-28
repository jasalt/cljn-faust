// Connects the REPL's window to the engine. The window's thread calls the first
// four, which use no Clojure. They may throw only for lack of memory; the window
// then drops a frame.
#pragma once

#include <cljn_faust/engine.hpp>
#include <cljn_faust/gui/live.hpp>

namespace cfaust
{
  // False if the control side is busy, as during a long warm-up.
  inline bool gui_params(int i, std::vector<cfaust_gui::live_param> &to)
  {
    std::unique_lock<std::mutex> const l{ eng.control, std::try_to_lock };
    if(!l || i < 0 || i >= slot_count) return false;
    if(voice *v = eng.slots[i].newest)
      for(param const *p : v->shared_params())
        to.push_back({ p->path, p->value.load(std::memory_order_relaxed), p->init, p->lo, p->hi, p->step });
    return true;
  }
  inline std::string gui_set(int slot, std::string const &path, double v)
  {
    try
    {
      param_changes c{ { path, v } };
      set_params(slot, c);
      return "";
    }
    catch(std::exception const &e) { return e.what(); }
  }
  inline void gui_scope(float *to, int n)
  {
    unsigned const from = eng.scope_head.load(std::memory_order_acquire) - unsigned(n);
    for(int i = 0; i < n; ++i) to[i] = eng.scope[(from + unsigned(i)) % engine::scope_size].load(std::memory_order_relaxed);
  }
  inline cfaust_gui::live_stats gui_stats()
  {
    return { eng.xruns.load(), eng.bad_samples.load(), 1.0e-6 * double(eng.max_block_ns.load()) };
  }

  // In the JIT this code is freed before exit handlers run, but after its static
  // objects are destroyed. The window's thread must have stopped calling it.
  struct gui_closer { ~gui_closer() { cfaust_gui::close_window(); } };
  inline gui_closer closes_gui_first;

  [[nodiscard]] inline std::string open_gui() { return cfaust_gui::open_window({ gui_params, gui_set, gui_scope, gui_stats }); }
  inline void add_gui_synth(cfaust_gui::live_synths &all, long long slot, std::string const &name)
  {
    all.push_back({ to_int(slot, "the slot"), name });
  }

  // For tests: drags a control up by so many pixels, or types into it.
  inline bool gui_has(std::string const &control)
  {
    int x, y;
    return cfaust_gui::find_control(control, x, y);
  }
  inline bool gui_drag(std::string const &control, long long up)
  {
    int x, y;
    return cfaust_gui::find_control(control, x, y) && cfaust_gui::drag(x, y, x, to_int(y - static_cast<long long>(to_int(up, "the distance")), "the distance"));
  }
  inline bool gui_type(std::string const &control, std::string const &digits)
  {
    int x, y;
    return cfaust_gui::find_control(control, x, y) && cfaust_gui::type_text(x, y, digits);
  }
}
