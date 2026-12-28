// Makes each allocation of a plugin's callbacks fail in turn: they must report it
// instead of throwing into the host. Also a window whose drawing throws. PLUGIN is
// the source of a plugin with a window.
#include PLUGIN

#include <X11/Xlib.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <new>

static thread_local long countdown = 0; // the allocation that fails; 0 for none
void *operator new(std::size_t n)
{
  if(countdown > 0 && --countdown == 0) throw std::bad_alloc{};
  if(void *p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc{};
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

namespace
{
  int failed = 0;
  void check(bool ok, char const *what)
  {
    failed += !ok;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  }

  // Calls f, which returns whether it succeeded, until no allocation fails.
  template <class F>
  void each_failure(char const *what, F f)
  {
    int refused = 0;
    bool thrown = false, done = false;
    for(long k = 1; k < 100000 && !done && !thrown; ++k)
    {
      countdown = k;
      bool ok = false;
      try { ok = f(); }
      catch(...) { thrown = true; }
      done = countdown > 0; // all allocations were made
      countdown = 0;
      if(done && !ok) break;
      refused += !ok;
    }
    std::printf("     %s: %d failures\n", what, refused);
    check(done && !thrown && refused > 0, what);
  }

  void const *extension(clap_host_t const *, char const *id)
  {
    static clap_host_timer_support_t const timers = { [](clap_host_t const *, uint32_t, clap_id *t) { *t = 1; return true; },
                                                      [](clap_host_t const *, clap_id) { return true; } };
    return std::strcmp(id, CLAP_EXT_TIMER_SUPPORT) ? nullptr : &timers;
  }
}

int main()
{
  auto const nothing = [](clap_host_t const *) {};
  clap_host_t const host = { CLAP_VERSION_INIT, nullptr, "faults", "", "", "1", extension, nothing, nothing, nothing };
  auto const *f = static_cast<clap_plugin_factory_t const *>(clap_entry.get_factory(CLAP_PLUGIN_FACTORY_ID));
  clap_plugin_t const *p = nullptr;
  each_failure("create", [&] { return (p = f->create_plugin(f, &host, plugin_id)) != nullptr; });
  check(p && p->init(p), "init");
  if(!p) return 1;
  each_failure("activate", [&] {
    p->deactivate(p);
    return p->activate(p, 48000, 1, 512);
  });
  auto const *state = static_cast<clap_plugin_state_t const *>(p->get_extension(p, CLAP_EXT_STATE));
  static char saved[4096];
  static size_t size, at;
  clap_ostream_t const os = { nullptr, [](clap_ostream_t const *, void const *b, uint64_t n) {
    if(size + n > sizeof saved) return int64_t(-1);
    std::memcpy(saved + size, b, n);
    size += n;
    return int64_t(n);
  } };
  clap_istream_t const is = { nullptr, [](clap_istream_t const *, void *b, uint64_t n) {
    n = std::min<uint64_t>(n, size - at);
    std::memcpy(b, saved + at, n);
    at += n;
    return int64_t(n);
  } };
  each_failure("save", [&] { size = 0; return state->save(p, &os); });
  each_failure("load", [&] { at = 0; return state->load(p, &is); });

  Display *d = XOpenDisplay(nullptr);
  if(!d) { std::puts("FAIL no display"); return 1; }
  Window const parent = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 400, 300, 0, 0, 0);
  XMapWindow(d, parent);
  XSync(d, False);
  auto const *gui = static_cast<clap_plugin_gui_t const *>(p->get_extension(p, CLAP_EXT_GUI));
  auto const *timer = static_cast<clap_plugin_timer_support_t const *>(p->get_extension(p, CLAP_EXT_TIMER_SUPPORT));
  auto &w = self(p)->gui;
  auto const controls = w.controls;
  int throws = 0;
  // In the middle of the page, so that ImGui has to close it.
  w.controls = [&]() -> std::vector<cfaust_gui::control> {
    ImGui::PushID("cut short");
    ImGui::BeginChild("cut short");
    ++throws;
    throw std::bad_alloc{};
  };
  clap_window_t cw{};
  cw.api = CLAP_WINDOW_API_X11;
  cw.x11 = parent;
  check(gui->create(p, CLAP_WINDOW_API_X11, false) && gui->set_parent(p, &cw) && gui->show(p), "a window opens");
  auto const run = [&] { for(int i = 0; i < 20; ++i) { timer->on_timer(p, 1); usleep(5000); } };
  run();
  check(throws > 1, "a frame that throws is cut short, and the next one is tried");
  int drawn = 0;
  w.controls = [&] { ++drawn; return controls(); };
  run();
  check(drawn > 1, "and drawing recovers");
  gui->destroy(p);
  p->deactivate(p);
  p->destroy(p);
  std::puts(failed ? "faults FAILED" : "faults ok");
  return failed != 0;
}
