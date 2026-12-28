// See live.hpp. Adapted from ../planet-synth.
#include <cljn_faust/gui/live.hpp>
#include <cljn_faust/gui/panel.hpp>
#include <cljn_faust/gui/window.hpp>

#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <unistd.h>

namespace cfaust_gui
{
  namespace
  {
    // `one` lets one caller at a time open, close or take pictures; `gate`
    // guards what callers and the window's thread share.
    std::mutex one, gate;
    std::condition_variable changed;
    std::thread thread;
    std::atomic<bool> stop{ false }, opened{ false }, raise{ false };
    std::atomic<long> frames{ 0 };
    std::atomic<std::uintptr_t> id{ 0 };
    // guarded by gate
    live_synths synths;
    std::string error, failure, wanted;
    bool started{ false }, saved{ false };
    char const *thread_problem{ "" }; // not a string, as memory may be what is short
    places shown;

    bool save(window const &w, std::string const &path)
    {
      if(w.captured.empty()) return false;
      std::FILE *f = std::fopen(path.c_str(), "wb");
      if(!f) return false;
      int const pad = (4 - w.width * 3 % 4) % 4;
      std::uint32_t const head[] = { 54u + std::uint32_t((w.width * 3 + pad) * w.height), 0, 54, 40, std::uint32_t(w.width),
                                     std::uint32_t(w.height), 1u | 24u << 16, 0, 0, 0, 0, 0, 0 };
      std::fputs("BM", f);
      std::fwrite(head, 4, 13, f);
      for(int y = 0; y < w.height; ++y)
      {
        std::uint8_t const *p = w.captured.data() + std::size_t(y) * std::size_t(w.width) * 3;
        for(int x = 0; x < w.width; ++x, p += 3)
          for(int c : { p[2], p[1], p[0] }) std::fputc(c, f);
        for(int i = 0; i < pad; ++i) std::fputc(0, f);
      }
      // The stream remembers an error of any write above.
      bool const written = !std::ferror(f);
      return std::fclose(f) == 0 && written;
    }

    // Used by the window's thread only.
    struct page
    {
      live_engine engine;
      std::vector<std::vector<live_param>> last{ 64 }; // by slot
      std::string refused; // the last change that failed

      void scope()
      {
        constexpr int n = 512;
        float s[2 * n];
        engine.scope(s, 2 * n);
        // Start where the sound rises through zero, so that steady tones stand still.
        int from = 0;
        while(from < n - 1 && !(s[from] <= 0 && s[from + 1] > 0)) ++from;
        if(from == n - 1) from = 0;
        ImVec2 const at = ImGui::GetCursorScreenPos(), size(ImGui::GetContentRegionAvail().x, 110);
        ImGui::Dummy(size);
        ImDrawList &d = *ImGui::GetWindowDrawList();
        ImVec2 const end(at.x + size.x, at.y + size.y);
        float const mid = at.y + size.y / 2;
        d.AddRectFilled(at, end, IM_COL32(16, 20, 24, 255), 4);
        d.AddLine(ImVec2(at.x, mid), ImVec2(end.x, mid), IM_COL32(48, 64, 76, 255));
        ImVec2 line[n];
        for(int i = 0; i < n; ++i)
          line[i] = ImVec2(at.x + size.x * float(i) / (n - 1), mid - std::clamp(s[from + i], -1.0f, 1.0f) * size.y / 2);
        d.AddPolyline(line, n, IM_COL32(96, 208, 160, 255), 1.5f);
      }

      void draw()
      {
        live_synths all;
        std::string message;
        {
          std::lock_guard const l(gate);
          all = synths;
          message = error;
        }
        places found;
        begin_page();
        scope();
        live_stats const s = engine.stats();
        ImGui::TextDisabled("xruns %lld   worst block %.2f ms", s.xruns, s.max_block_ms);
        if(s.bad_samples)
        {
          ImGui::SameLine();
          ImGui::TextColored(ImVec4(0.88f, 0.31f, 0.31f, 1), "bad samples %lld", s.bad_samples);
        }
        for(std::string const &m : { message, refused })
          if(!m.empty())
          {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.88f, 0.31f, 0.31f, 1));
            ImGui::TextWrapped("%s", m.c_str());
            ImGui::PopStyleColor();
          }
        if(ImGui::BeginChild("synths"))
        {
          if(all.empty()) ImGui::TextUnformatted("Nothing is playing.");
          for(auto const &[slot, name] : all)
          {
            auto &params = last[std::size_t(slot) % last.size()];
            if(std::vector<live_param> now; engine.params(slot, now)) params = std::move(now);
            ImGui::PushID(name.c_str());
            ImGui::SeparatorText(name.c_str());
            std::vector<control> controls;
            for(auto const &p : params) controls.push_back({ p.path, p.value, p.init, p.lo, p.hi, p.step });
            places here;
            draw_controls(controls, [&, slot = slot](control const &c, edit what, double v) {
              if(what == edit::value) refused = engine.set(slot, c.path, v);
            }, &here);
            for(auto const &[path, at] : here) found[name + " " + path] = at;
            ImGui::PopID();
          }
        }
        ImGui::EndChild();
        end_page();
        std::lock_guard const l(gate);
        shown = std::move(found);
      }
    };

    void show_window(live_engine const &e)
    {
      page p;
      p.engine = e;
      window w;
      w.draw = [&] { p.draw(); };
      bool const ok = w.open("cljn-faust", 540, 620);
      if(ok)
      {
        w.show();
        for(int i = 0; i < 60 && !w.frames; ++i) w.update(1 / 60.0);
        // If the process exits with the window open, close it before Mesa frees
        // its tables. Exit handlers run in reverse order and Mesa adds its own
        // up to the first frame, so add ours after that.
        static std::once_flag once;
        std::call_once(once, [] { std::atexit([] { close_window(); }); });
      }
      {
        std::lock_guard const l(gate);
        started = true;
        opened = ok;
        failure = ok ? "" : "can't open a window: " + w.error;
        id = w.native();
      }
      changed.notify_all();
      std::string shot;
      while(ok && !stop && !w.closing)
      {
        if(raise.exchange(false)) w.show();
        {
          std::lock_guard const l(gate);
          if(shot.empty() && !wanted.empty())
          {
            shot = wanted;
            w.capture = true;
          }
        }
        auto const next = std::chrono::steady_clock::now() + std::chrono::microseconds(16667);
        w.update(0);
        frames = w.frames;
        if(!shot.empty() && !w.capture)
        {
          bool const good = save(w, shot);
          shot.clear();
          std::lock_guard const l(gate);
          wanted.clear();
          saved = good;
          changed.notify_all();
        }
        std::this_thread::sleep_until(next);
      }
    }

    // The window's thread. An exception that left it would end the process, so it
    // closes the window instead, or fails the open that waits for it.
    void run(live_engine e) noexcept
    {
      char const *problem = nullptr;
      try { show_window(e); }
      catch(std::exception const &x)
      {
        problem = "can't open a window: an error in its thread";
        std::fprintf(stderr, "cljn-faust: the window closed: %s\n", x.what());
      }
      catch(...) { problem = "can't open a window: an error in its thread"; }
      std::lock_guard const l(gate);
      if(!started && problem) thread_problem = problem;
      started = true;
      opened = false;
      id = 0;
      wanted.clear();
      shown.clear();
      changed.notify_all();
    }

    // Sends events straight to the window, without moving the real pointer. A
    // connection of its own, as Xlib is used from several threads.
    struct sender
    {
      Display *d{ XOpenDisplay(nullptr) };
      Window to{ Window(id.load()) };
      ~sender() { if(d) XCloseDisplay(d); }
      sender() = default;
      sender(sender const &) = delete;
      sender &operator=(sender const &) = delete;
      explicit operator bool() const { return d && to; }
      void send(XEvent &e)
      {
        XSendEvent(d, to, False, NoEventMask, &e);
        XFlush(d);
        usleep(40000);
      }
      void pointer(int type, int x, int y, unsigned state)
      {
        XEvent e{};
        e.type = type;
        if(type == MotionNotify)
        {
          e.xmotion.window = to; e.xmotion.root = DefaultRootWindow(d);
          e.xmotion.x = x; e.xmotion.y = y; e.xmotion.state = state; e.xmotion.same_screen = True;
        }
        else
        {
          e.xbutton.window = to; e.xbutton.root = DefaultRootWindow(d);
          e.xbutton.x = x; e.xbutton.y = y; e.xbutton.button = Button1; e.xbutton.state = state; e.xbutton.same_screen = True;
        }
        send(e);
      }
      void key(KeySym k)
      {
        for(int type : { KeyPress, KeyRelease })
        {
          XEvent e{};
          e.xkey.type = type; e.xkey.display = d; e.xkey.window = to; e.xkey.root = DefaultRootWindow(d);
          e.xkey.keycode = XKeysymToKeycode(d, k); e.xkey.same_screen = True;
          send(e);
        }
      }
    };
  }

  void close_window()
  {
    std::lock_guard const l(one);
    stop = true;
    if(thread.joinable()) thread.join();
  }
  std::string open_window(live_engine const &e)
  {
    std::lock_guard const l(one);
    if(opened)
    {
      raise = true;
      return "";
    }
    if(thread.joinable()) thread.join(); // closed by the user
    stop = false;
    started = false;
    failure.clear();
    thread_problem = "";
    frames = 0;
    thread = std::thread(run, e);
    std::unique_lock lock(gate);
    changed.wait(lock, [] { return started; });
    return failure.empty() ? thread_problem : failure;
  }
  bool window_open() { return opened; }
  long window_frames() { return frames; }
  void show_synths(live_synths const &all)
  {
    std::lock_guard const l(gate);
    synths = all;
  }
  void show_error(std::string const &message)
  {
    std::lock_guard const l(gate);
    error = message;
  }

  bool screenshot(std::string const &path)
  {
    if(path.find('\0') != std::string::npos) return false; // fopen would stop there
    std::lock_guard const l(one);
    std::unique_lock lock(gate);
    if(!opened) return false;
    saved = false;
    wanted = path;
    changed.wait_for(lock, std::chrono::seconds(3), [] { return wanted.empty(); });
    wanted.clear();
    return saved;
  }
  bool find_control(std::string const &name, int &x, int &y)
  {
    std::lock_guard const l(gate);
    auto const f = shown.find(name);
    if(f == shown.end()) return false;
    x = int(f->second.x);
    y = int(f->second.y);
    return true;
  }
  bool drag(int x0, int y0, int x1, int y1)
  {
    sender s;
    if(!s) return false;
    s.pointer(MotionNotify, x0, y0, 0);
    s.pointer(ButtonPress, x0, y0, 0);
    for(int i = 1; i <= 5; ++i) s.pointer(MotionNotify, x0 + (x1 - x0) * i / 5, y0 + (y1 - y0) * i / 5, Button1Mask);
    s.pointer(ButtonRelease, x1, y1, Button1Mask);
    return true;
  }
  bool type_text(int x, int y, std::string const &digits)
  {
    if(!drag(x, y, x, y)) return false;
    usleep(400000); // so that the next click isn't a double-click
    sender s;
    if(!s) return false;
    s.key(XK_End);
    for(int i = 0; i < 24; ++i) s.key(XK_BackSpace);
    for(char const c : digits) s.key(KeySym(c)); // Latin-1 keysyms are the characters
    s.key(XK_Return);
    return true;
  }
  bool ask_to_close()
  {
    sender s;
    if(!s) return false;
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = s.to;
    e.xclient.message_type = XInternAtom(s.d, "WM_PROTOCOLS", False);
    e.xclient.format = 32;
    e.xclient.data.l[0] = long(XInternAtom(s.d, "WM_DELETE_WINDOW", False));
    s.send(e);
    return true;
  }
}
