// The window of the REPL, in target/gui/libcfaust_gui.so. It has a thread of its
// own, which runs no Clojure code. No Pugl, ImGui or X11 names here, so that the
// JIT doesn't have to compile them.
#pragma once

#include <string>
#include <vector>

namespace cfaust_gui
{
  struct live_param
  {
    std::string path;
    double value, init, lo, hi, step;
  };
  struct live_stats
  {
    long long xruns{ 0 }, bad_samples{ 0 };
    double max_block_ms{ 0 };
  };
  // How the window reads and changes the engine. Its thread calls these. One
  // that throws costs a frame. `params` may return false to keep what was shown before.
  struct live_engine
  {
    bool (*params)(int slot, std::vector<live_param> &to);
    std::string (*set)(int slot, std::string const &path, double v); // returns an error or ""
    void (*scope)(float *to, int n);
    live_stats (*stats)();
  };

  struct live_synth { int slot; std::string name; };
  using live_synths = std::vector<live_synth>;

  // Any thread. open returns "" or what went wrong, and raises an open window.
  [[nodiscard]] std::string open_window(live_engine const &e);
  void close_window();
  bool window_open();
  void show_synths(live_synths const &all);
  void show_error(std::string const &message); // "" for none

  // For tests and pictures. Points are in window coordinates.
  [[nodiscard]] bool screenshot(std::string const &path); // BMP
  long window_frames();
  [[nodiscard]] bool find_control(std::string const &synth_and_path, int &x, int &y);
  [[nodiscard]] bool drag(int x0, int y0, int x1, int y1);
  [[nodiscard]] bool type_text(int x, int y, std::string const &digits); // click, type and Enter
  [[nodiscard]] bool ask_to_close();
}
