// For coexistence.jank.
#pragma once

#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>
#include <faust/dsp/libfaust-box.h>
#include <faust/dsp/llvm-dsp.h>
#include <faust/dsp/interpreter-dsp.h>

namespace fx {
  using clk = std::chrono::steady_clock;
  inline double ms(clk::time_point a) { return std::chrono::duration<double, std::milli>(clk::now() - a).count(); }

  // process = _ * k;
  inline bool gain(double k, bool interp) {
    std::string err;
    auto t = clk::now();
    createLibContext();
    Box b = boxMul(boxWire(), boxReal(k));
    dsp_factory *f = interp
      ? static_cast<dsp_factory*>(createInterpreterDSPFactoryFromBoxes("g", b, 0, nullptr, err))
      : static_cast<dsp_factory*>(createDSPFactoryFromBoxes("g", b, 0, nullptr, "", err, -1));
    destroyLibContext();
    if(!f) { std::cout << "factory failed: " << err << std::endl; return false; }
    double const tc = ms(t);
    ::dsp *d = f->createDSPInstance();
    d->init(48000);
    std::vector<float> in(64, 1.0f), out(64, 0.0f);
    float *ip[] = { in.data() }; float *op[] = { out.data() };
    d->compute(64, ip, op);
    bool ok = true;
    for(float x : out) ok = ok && std::fabs(x - k) < 1e-6;
    std::cout << (interp ? "interp" : "llvm  ") << " k=" << k << " out=" << out[63]
              << " compile_ms=" << tc << " ok=" << ok << std::endl;
    delete d;
    if(interp) deleteInterpreterDSPFactory(static_cast<interpreter_dsp_factory*>(f));
    else deleteDSPFactory(static_cast<llvm_dsp_factory*>(f));
    return ok;
  }

  // Ill-typed: (_,_) : _ must give an error, not a crash.
  inline bool bad() {
    std::string err;
    createLibContext();
    Box b = boxSeq(boxPar(boxWire(), boxWire()), boxWire());
    auto *f = createDSPFactoryFromBoxes("bad", b, 0, nullptr, "", err, -1);
    destroyLibContext();
    std::cout << "bad graph: factory=" << (f != nullptr) << " err=" << err << std::endl;
    return f == nullptr && !err.empty();
  }
}
