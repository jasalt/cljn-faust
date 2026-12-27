// For concurrent.jank.
#pragma once

#include <cljn_faust/locale.hpp>
#include <cljn_faust/native_test.hpp>
#include <atomic>
#include <chrono>
#include <gc/gc.h>
#include <iostream>
#include <thread>
namespace conc {
  inline std::atomic<bool> stop{ false };
  inline std::atomic<int> compiles{ 0 }, bad{ 0 }, blocks{ 0 }, late{ 0 };
  inline std::atomic<long> worst_us{ 0 };
  inline std::thread worker, audio;
  inline char const *src = "import(\"stdfaust.lib\"); process = os.sawtooth(110) : fi.resonlp(1200,3,0.3) <: dm.zita_light;";

  // Not registered with the GC, like a real compiler or audio thread.
  inline void start() {
    worker = std::thread([] {
      while(!stop) { std::string err; auto r = cljn_faust_test::render_source(src, compiles % 4 == 3, err);
        if(r.empty()) { ++bad; std::cerr << "compile failed: " << err << std::endl; } ++compiles; } });
  }
  // Renders 256 frames every 5.33 ms and times each block.
  inline void start_audio() {
    static ::dsp *d = [] { std::string err; char const *av[] = { "-I", std::getenv("FAUST_LIBRARIES"), nullptr }; int i, o;
      createLibContext(); Box b = DSPToBoxes("a", src, 2, av, &i, &o, err);
      auto *f = createDSPFactoryFromBoxes("a", b, 0, nullptr, "", err, -1); destroyLibContext();
      auto *x = f->createDSPInstance(); x->init(48000); return x; }();
    audio = std::thread([] {
      std::vector<float> l(256), r(256); float *op[] = { l.data(), r.data() };
      auto next = std::chrono::steady_clock::now(); auto const period = std::chrono::microseconds(5333);
      while(!stop) { auto t = std::chrono::steady_clock::now(); d->compute(256, nullptr, op); auto e = std::chrono::steady_clock::now();
        long us = std::chrono::duration_cast<std::chrono::microseconds>(e - t).count(); if(us > worst_us) worst_us = us;
        next += period; if(e > next) { ++late; next = e; } ++blocks; std::this_thread::sleep_until(next); } });
  }
  inline void finish() { stop = true; worker.join(); audio.join();
    std::cout << "faust compiles=" << compiles << " failed=" << bad << " audio blocks=" << blocks << " late=" << late << " worst_block_us=" << worst_us << std::endl; }
  inline void gc() { GC_gcollect(); }
}
