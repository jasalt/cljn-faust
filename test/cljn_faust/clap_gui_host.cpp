// Embeds two instances of a plugin in X11 windows, as a host does, and drags the
// first control of one:  clap_gui_host x.clap
// The control must be a knob in the top left corner. Adapted from ../planet-synth.
#include <clap/clap.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace
{
  Display *display;
  int failed = 0;
  void check(bool ok, char const *what)
  {
    failed += !ok;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  }

  struct instance
  {
    clap_host_t host{};
    clap_plugin_t const *plugin{};
    clap_plugin_gui_t const *gui{};
    clap_plugin_timer_support_t const *ticks{};
    clap_plugin_params_t const *params{};
    std::set<clap_id> timers;
    std::string order; // b, v and e: gesture begin, value and gesture end
    double sent{ NAN };
    bool full{ false }; // refuse events
    int flushes{ 0 };
    Window parent{};
  };
  instance &of(clap_host_t const *h) { return *static_cast<instance *>(h->host_data); }

  void const *extension(clap_host_t const *, char const *id)
  {
    static clap_id next = 1;
    static clap_host_timer_support_t const timers = {
      [](clap_host_t const *h, uint32_t, clap_id *t) { of(h).timers.insert(*t = next++); return true; },
      [](clap_host_t const *h, clap_id t) { return of(h).timers.erase(t) == 1; }
    };
    static clap_host_params_t const params = { [](clap_host_t const *, clap_param_rescan_flags) {},
                                               [](clap_host_t const *, clap_id, clap_param_clear_flags) {},
                                               [](clap_host_t const *h) { ++of(h).flushes; } };
    if(!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &timers;
    return std::strcmp(id, CLAP_EXT_PARAMS) ? nullptr : &params;
  }

  void flush(instance &i, clap_event_param_value_t *change = nullptr)
  {
    clap_input_events_t const in = { change, [](clap_input_events_t const *e) { return e->ctx ? 1u : 0u; },
                                     [](clap_input_events_t const *e, uint32_t) { return static_cast<clap_event_header_t const *>(e->ctx); } };
    clap_output_events_t const out = { &i, [](clap_output_events_t const *o, clap_event_header_t const *h) {
      auto &to = *static_cast<instance *>(o->ctx);
      if(to.full) return false;
      if(h->type == CLAP_EVENT_PARAM_VALUE) to.sent = reinterpret_cast<clap_event_param_value_t const *>(h)->value;
      to.order += h->type == CLAP_EVENT_PARAM_VALUE ? 'v' : h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN ? 'b' : 'e';
      return true;
    } };
    i.params->flush(i.plugin, &in, &out);
  }
  void run(std::vector<instance *> const &all, int ms)
  {
    for(int t = 0; t < ms; t += 16)
    {
      for(auto *i : all)
      {
        flush(*i);
        for(clap_id const id : std::set<clap_id>(i->timers)) i->ticks->on_timer(i->plugin, id);
      }
      for(XEvent e; XPending(display);) XNextEvent(display, &e);
      usleep(16000);
    }
  }
  double value(instance const &i, clap_id id)
  {
    double v = NAN;
    i.params->get_value(i.plugin, id, &v);
    return v;
  }

  void create(instance &i, clap_plugin_factory_t const *f)
  {
    auto const nothing = [](clap_host_t const *) {};
    i.host = { CLAP_VERSION_INIT, &i, "clap_gui_host", "", "", "1", extension, nothing, nothing, nothing };
    i.plugin = f->create_plugin(f, &i.host, f->get_plugin_descriptor(f, 0)->id);
    if(!i.plugin || !i.plugin->init(i.plugin)) { std::puts("FAIL create"); std::exit(1); }
    auto ext = [&](char const *id) { return i.plugin->get_extension(i.plugin, id); };
    i.gui = static_cast<clap_plugin_gui_t const *>(ext(CLAP_EXT_GUI));
    i.ticks = static_cast<clap_plugin_timer_support_t const *>(ext(CLAP_EXT_TIMER_SUPPORT));
    i.params = static_cast<clap_plugin_params_t const *>(ext(CLAP_EXT_PARAMS));
  }
  bool open(instance &i, int y)
  {
    uint32_t w = 0, h = 0;
    if(!i.gui->create(i.plugin, CLAP_WINDOW_API_X11, false) || !i.gui->get_size(i.plugin, &w, &h)) return false;
    i.parent = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, y, w, h, 0, 0, 0);
    XSetWindowAttributes unmanaged{};
    unmanaged.override_redirect = True;
    XChangeWindowAttributes(display, i.parent, CWOverrideRedirect, &unmanaged);
    XMapWindow(display, i.parent);
    XSync(display, False);
    clap_window_t cw{};
    cw.api = CLAP_WINDOW_API_X11;
    cw.x11 = i.parent;
    return i.gui->set_parent(i.plugin, &cw) && i.gui->show(i.plugin);
  }
  void close(instance &i)
  {
    i.gui->destroy(i.plugin);
    XDestroyWindow(display, i.parent);
    XSync(display, False);
  }

  Window child(instance const &i)
  {
    Window root, parent, *list = nullptr, found = 0;
    unsigned n = 0;
    if(XQueryTree(display, i.parent, &root, &parent, &list, &n) && n == 1) found = list[0];
    if(list) XFree(list);
    return found;
  }
  std::vector<unsigned long> pixels(instance const &i, int *wide = nullptr)
  {
    std::vector<unsigned long> out;
    Window const w = child(i);
    XWindowAttributes a{};
    if(!w || !XGetWindowAttributes(display, w, &a) || a.map_state != IsViewable) return out;
    XImage *m = XGetImage(display, w, 0, 0, unsigned(a.width), unsigned(a.height), AllPlanes, ZPixmap);
    if(!m) return out;
    if(wide) *wide = a.width;
    for(int y = 0; y < a.height; ++y)
      for(int x = 0; x < a.width; ++x) out.push_back(XGetPixel(m, x, y));
    XDestroyImage(m);
    return out;
  }
  bool drawn(instance const &i)
  {
    auto const p = pixels(i);
    return std::set<unsigned long>(p.begin(), p.end()).size() > 10;
  }

  void mouse(std::vector<instance *> const &all, Window w, int type, int y)
  {
    XEvent e{};
    e.type = type;
    if(type == MotionNotify)
    {
      e.xmotion.window = w; e.xmotion.root = DefaultRootWindow(display);
      e.xmotion.x = 50; e.xmotion.y = y; e.xmotion.same_screen = True;
    }
    else
    {
      e.xbutton.window = w; e.xbutton.root = DefaultRootWindow(display);
      e.xbutton.x = 50; e.xbutton.y = y; e.xbutton.button = Button1; e.xbutton.same_screen = True;
    }
    XSendEvent(display, w, False, NoEventMask, &e);
    XFlush(display);
    run(all, 48);
  }
}

int main(int argc, char **argv)
{
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  display = XOpenDisplay(nullptr);
  void *so = argc > 1 ? dlopen(argv[1], RTLD_NOW | RTLD_LOCAL) : nullptr;
  if(!display || !so) { std::printf("FAIL %s\n", display ? dlerror() : "no display"); return 1; }
  auto const *entry = static_cast<clap_plugin_entry_t const *>(dlsym(so, "clap_entry"));
  entry->init(argv[1]);
  auto const *factory = static_cast<clap_plugin_factory_t const *>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  {
    // Qtractor finds out about windows through a host without extensions.
    auto const nothing = [](clap_host_t const *) {};
    clap_host_t const bare = { CLAP_VERSION_INIT, nullptr, "bare", "", "", "1",
                               [](clap_host_t const *, char const *) -> void const * { return nullptr; }, nothing, nothing, nothing };
    auto const *p = factory->create_plugin(factory, &bare, factory->get_plugin_descriptor(factory, 0)->id);
    p->init(p);
    auto const *g = static_cast<clap_plugin_gui_t const *>(p->get_extension(p, CLAP_EXT_GUI));
    check(g && g->is_api_supported(p, CLAP_WINDOW_API_X11, false) && !g->create(p, CLAP_WINDOW_API_X11, false),
          "without timers it says it has a window, but opens none");
    p->destroy(p);
  }
  {
    instance a, b;
    std::vector<instance *> const both{ &a, &b };
    create(a, factory);
    create(b, factory);
    bool const ok = a.gui && open(a, 0) && open(b, 450);
    check(ok, "two windows open");
    if(!ok) return 1;
    run(both, 400);
    check(drawn(a) && drawn(b), "both draw");

    clap_param_info_t info{};
    a.params->get_info(a.plugin, 0, &info);
    double const before = value(a, info.id);
    auto const a0 = pixels(a), b0 = pixels(b);
    a.full = true;
    mouse(both, child(a), MotionNotify, 31);
    mouse(both, child(a), ButtonPress, 31);
    for(int y = 21; y >= -19; y -= 10) mouse(both, child(a), MotionNotify, y);
    mouse(both, child(a), ButtonRelease, -19);
    check(a.order.empty(), "a host that takes no events gets none");
    a.full = false;
    run(both, 100);
    size_t const n = a.order.size();
    check(n > 2 && a.order == "b" + std::string(n - 2, 'v') + "e", "a drag is one gesture, sent later if need be");
    check(a.sent > before && a.sent == value(a, info.id), "it raises the value");
    check(a.flushes > 0 && b.order.empty() && value(b, info.id) == before, "of this instance only");
    check(pixels(a) != a0 && pixels(b) == b0, "and moves its knob");

    clap_event_param_value_t v{};
    v.header = { sizeof v, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
    v.param_id = info.id;
    v.value = info.max_value;
    flush(b, &v);
    run(both, 100);
    check(pixels(b) != b0 && b.order.empty(), "automation moves the knob and isn't sent back");

    check(a.gui->set_size(a.plugin, 300, 200), "resizes");
    XResizeWindow(display, a.parent, 300, 200);
    run(both, 200);
    int wide = 0;
    check(pixels(a, &wide).size() == 300 * 200 && wide == 300 && drawn(a), "to the size asked for");
    a.gui->hide(a.plugin);
    run(both, 50);
    check(pixels(a).empty() && drawn(b), "hides alone");
    a.gui->show(a.plugin);
    run(both, 100);
    check(drawn(a), "shows again");
    a.order.clear();
    mouse(both, child(a), ButtonPress, 31);
    close(a);
    run(both, 50);
    check(a.timers.empty() && a.order.size() >= 2 && a.order.back() == 'e', "closing while dragging ends the gesture");
    bool again = true;
    for(int k = 0; k < 3; ++k)
    {
      again = again && open(a, 0);
      run(both, 100);
      again = again && drawn(a) && drawn(b);
      if(k < 2) close(a);
    }
    check(again, "opens again, three times");
    close(b);
    b.plugin->destroy(b.plugin);
    run({ &a }, 50);
    check(drawn(a), "survives the other instance");
    a.plugin->destroy(a.plugin); // with its window open
    check(a.timers.empty(), "a removed plugin leaves no timer");
  }
  entry->deinit();
  std::puts(failed ? "gui FAILED" : "gui ok");
  return failed != 0;
}
