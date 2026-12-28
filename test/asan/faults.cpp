// The engine and the REPL's window when things fail. Run with test/asan/run, which
// also reports leaks. Uses the plain C++ sounds of test/tsan instead of libfaust.
#include <cljn_faust/engine.hpp>
#include <cljn_faust/gui/engine_link.hpp>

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

  struct tone : ::dsp
  {
    float level{ 0.5f }, gate{ 0 }, freq{ 0 };
    int getNumInputs() override { return 0; }
    int getNumOutputs() override { return 1; }
    void buildUserInterface(UI *ui) override
    {
      ui->openVerticalBox("tone");
      ui->addHorizontalSlider("level", &level, 0.5f, 0, 1, 0.01f);
      ui->addHorizontalSlider("freq", &freq, 0, 0, 20000, 1);
      ui->addButton("gate", &gate);
      ui->closeBox();
    }
    int getSampleRate() override { return 48000; }
    void init(int) override {}
    void instanceInit(int) override {}
    void instanceConstants(int) override {}
    void instanceResetUserInterface() override {}
    void instanceClear() override {}
    ::dsp *clone() override { return new tone; }
    void metadata(Meta *) override {}
    void compute(int n, FAUSTFLOAT **, FAUSTFLOAT **out) override { std::fill(out[0], out[0] + n, level); }
  };

  template <class F>
  void each_failure(char const *what, F f)
  {
    int refused = 0;
    bool done = false;
    while(!done && refused < 100000)
    {
      countdown = refused + 1;
      try { f(); done = true; }
      catch(std::bad_alloc const &) { ++refused; }
      countdown = 0;
    }
    std::printf("     %s: %d failures\n", what, refused);
    check(done && refused > 0, what);
  }

  bool eventually(bool (*f)())
  {
    for(int i = 0; i < 150; ++i)
    {
      if(f()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
  }
}

int main()
{
  using namespace cfaust;
  auto p = std::make_shared<processor>();
  p->owner = std::make_shared<code const>([] { return new tone; });
  processors.push_back(p);

  // The first handover, and one that carries parameters and renders a lead
  each_failure("play", [] { play_processor(0, 0); });
  each_failure("play again", [] { play_processor(0, 0); });
  each_failure("play notes", [] { play_notes(1, 0, 4); });
  note_on(1, 60, 1);
  each_failure("play notes again", [] { play_notes(1, 0, 4); });
  capture(4800, 256);
  check(live_voices == 2, "failed handovers leave no voices");

  // A window whose engine fails, then recovers
  static std::atomic<bool> broken{ true };
  static std::atomic<int> thrown{ 0 };
  cfaust_gui::live_engine const flaky{
    [](int i, std::vector<cfaust_gui::live_param> &to) {
      if(broken) { ++thrown; throw std::bad_alloc{}; }
      return gui_params(i, to);
    }, gui_set, gui_scope, gui_stats };
  cfaust_gui::live_synths all;
  add_gui_synth(all, 0, "tone");
  cfaust_gui::show_synths(all);
  std::string const problem = cfaust_gui::open_window(flaky);
  if(!problem.empty()) std::puts(problem.c_str());
  check(problem.empty(), "the window opens");
  check(eventually([] { return thrown > 3; }) && cfaust_gui::window_open(), "it survives an engine that throws");
  broken = false;
  check(eventually([] { return gui_has("tone tone/level"); }), "and draws again afterwards");
  check(!cfaust_gui::screenshot("/dev/full"), "a picture that can't be written is reported");
  check(cfaust_gui::screenshot("target/asan/window.bmp"), "and one that can is saved");
  cfaust_gui::close_window();
  std::puts(failed ? "faults FAILED" : "faults done");
  return failed != 0;
}
