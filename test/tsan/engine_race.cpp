// The engine under ThreadSanitizer: control threads use the whole control API
// while the null driver plays. Run with test/tsan/run.
#include <cljn_faust/engine.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
  // Not reset by reset_stats. Relaxed, so that it can't hide a race.
  std::atomic<long long> computed{ 0 };

  struct tone : ::dsp
  {
    bool notes, effect;
    float freq{ 220 }, gate{ 0 }, gain{ 0.5f }, phase{ 0 };
    int rate{ 48000 };
    tone(bool n, bool e) : notes{ n }, effect{ e } {}
    int getNumInputs() override { return effect ? 2 : 0; }
    int getNumOutputs() override { return 2; }
    void buildUserInterface(UI *ui) override
    {
      ui->openVerticalBox("tone");
      ui->addHorizontalSlider("freq", &freq, 220, 20, 2000, 1);
      ui->addHorizontalSlider("gain", &gain, 0.5f, 0, 1, 0.01f);
      if(notes) ui->addButton("gate", &gate);
      ui->closeBox();
    }
    int getSampleRate() override { return rate; }
    void init(int sr) override { instanceInit(sr); }
    void instanceInit(int sr) override { instanceConstants(sr); instanceResetUserInterface(); instanceClear(); }
    void instanceConstants(int sr) override { rate = sr; }
    void instanceResetUserInterface() override { freq = 220; gain = 0.5f; gate = 0; }
    void instanceClear() override { phase = 0; }
    ::dsp *clone() override { return new tone{ notes, effect }; }
    void metadata(Meta *) override {}
    void compute(int n, FAUSTFLOAT **in, FAUSTFLOAT **out) override
    {
      computed.fetch_add(1, std::memory_order_relaxed);
      for(int i = 0; i < n; ++i)
      {
        phase += freq / float(rate);
        phase -= std::floor(phase);
        float const s = effect ? 0 : (phase - 0.5f) * gain * (notes ? gate : 1.0f);
        for(int c = 0; c < 2; ++c) out[c][i] = effect ? in[c][i] * gain : s;
      }
    }
  };

  void require(bool ok, char const *what)
  {
    if(ok) return;
    std::fprintf(stderr, "engine-race FAILED: %s\n", what);
    std::_Exit(1);
  }

  // Shows that the sanitizer is at work.
  int deliberate_race()
  {
    int shared = 0;
    std::thread a{ [&] { for(int i = 0; i < 100000; ++i) ++shared; } };
    for(int i = 0; i < 100000; ++i) ++shared;
    a.join();
    std::printf("deliberate race: %d\n", shared);
    return 0;
  }
}

int main(int argc, char **argv)
{
  using namespace cfaust;
  if(argc > 2 && !std::strcmp(argv[2], "race")) return deliberate_race();
  std::string const wav = argv[1];
  int const seconds = argc > 2 ? std::atoi(argv[2]) : 10;
  for(auto [notes, effect] : { std::pair{ false, false }, { true, false }, { false, true } })
  {
    auto p = std::make_shared<processor>();
    p->owner = std::make_shared<code const>([notes = notes, effect = effect] { return new tone{ notes, effect }; });
    processors.push_back(p);
  }
  // Slots 0-3: tones; 4 and 5: notes; 6: effect
  for(int i = 0; i < 4; ++i) play_processor(i, 0);
  play_notes(4, 1, 4);
  play_notes(5, 1, 4);
  play_processor(6, 2);
  set_fade_ms(5);
  start_null(48000, 64);

  std::atomic<bool> stop{ false };
  std::atomic<long long> done[6]{};
  std::vector<std::thread> threads;
  auto repeat = [&](int id, int us, auto f) {
    threads.emplace_back([&, id, us, f] {
      for(int k = 0; !stop.load(); ++k)
      {
        f(k);
        done[id].fetch_add(1);
        std::this_thread::sleep_for(std::chrono::microseconds(us));
      }
    });
  };
  repeat(0, 3000, [](int k) { // swaps, some while the last one still fades or waits
    set_warm_up_ms(k % 50 == 0 ? 20 : 0);
    play_processor(k % 4, 0);
    if(k % 7 == 0) play_notes(4 + k % 2, 1, 1 + k % 5);
    if(k % 31 == 0) play_silence(3);
    if(k % 11 == 0) play_processor(6, 2);
  });
  repeat(1, 700, [](int k) { // notes; the queue may be full
    try
    {
      int const slot = 4 + k % 2;
      if(k % 97 == 0) notes_off(slot);
      else if(k % 3) note_on(slot, 40 + k % 40, 0.5);
      else note_off(slot, 40 + (k - 1) % 40);
      sounding_notes(slot);
    }
    catch(std::runtime_error const &) {}
  });
  repeat(2, 5000, [](int k) { // loops and tempo
    pattern p = new_pattern(1);
    for(int i = 0; i < k % 9; ++i) add_note(p, i / 9.0, 0.1, 50 + i, 0.5);
    set_loop(4 + k % 2, p);
    set_tempo(100 + k % 400);
  });
  repeat(3, 300, [](int k) { // parameters and mix
    param_changes changes{ { "freq", 100.0 + k % 900 }, { "gain", 0.5 } };
    set_params(k % 3, changes);
    list_params(k % 7);
    set_gain((k % 10) * 0.1);
    set_fade_ms(k % 12);
  });
  repeat(4, 900, [](int k) { // routes, reading, cleaning up
    set_route(k % 4, k % 3 ? 6 : k % 4);
    get_route(k % 4);
    scope(1024);
    eng.beat_now.load();
    collect();
    if(k % 500 == 499) reset_stats();
  });
  repeat(5, 60000, [&](int) { // recordings, back to back
    start_recording(wav);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    recording const r = stop_recording();
    require(r.frames > 0, "nothing was recorded");
    require(r.rate == 48000 && r.path == wav, "wrong recording");
  });

  // The driver also stops and starts while the others go on.
  for(int s = 0; s < seconds; ++s)
  {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if(s % 3 == 2) { stop_audio(); start_null(48000, s % 2 ? 64 : 256); }
  }
  stop = true;
  for(auto &t : threads) t.join();
  std::printf("{:computes %lld :since-reset {:blocks %lld :swaps %lld :xruns %lld} :done [%lld %lld %lld %lld %lld %lld]}\n", computed.load(), eng.blocks.load(),
              eng.swaps.load(), eng.xruns.load(), done[0].load(), done[1].load(), done[2].load(), done[3].load(),
              done[4].load(), done[5].load());
  for(auto &d : done) require(d > 0, "a control thread did nothing");
  require(eng.swaps > 0 && eng.blocks > 0, "nothing played");
  stop_audio();
  require(audio_thread_frees == 0, "the audio thread freed a voice");
  std::puts("engine-race done");
}
