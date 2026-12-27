// For signals.jank.
#pragma once

#include <cljn_faust/locale.hpp>
#include <cljn_faust/native_test.hpp>
#include <faust/dsp/libfaust-signal.h>
#include <functional>
#include <chrono>
#include <iostream>
namespace sg {
  using V = std::vector<std::vector<float>>;
  // Input channel c is a different ramp, so routing mistakes show.
  inline V run(::dsp *d) {
    d->init(48000); int const n = 512, ni = d->getNumInputs(), no = d->getNumOutputs();
    V in(ni, std::vector<float>(n)), out(no, std::vector<float>(n)); std::vector<float *> ip, op;
    for(int c = 0; c < ni; ++c) for(int k = 0; k < n; ++k) in[c][k] = float((k % 37) - 18) / 18.f * float(c + 1) * .3f;
    for(auto &v : in) ip.push_back(v.data()); for(auto &v : out) op.push_back(v.data());
    d->compute(n, ip.data(), op.data()); return out; }
  struct res { bool ok; int in, out; V v; std::string err; };
  template <class F> res go(F build) {
    res r{ false, 0, 0, {}, {} }; createLibContext(); auto *f = build(r.err); destroyLibContext();
    if(!f) return r; auto *d = f->createDSPInstance(); r.ok = true; r.in = d->getNumInputs(); r.out = d->getNumOutputs(); r.v = run(d); delete d; deleteDSPFactory(f); return r; }
  inline res box(std::function<Box()> b) { return go([&](std::string &e) { return createDSPFactoryFromBoxes("b", b(), 0, nullptr, "", e, -1); }); }
  inline res sig(std::function<tvec()> s) { return go([&](std::string &e) { auto v = s(); return createDSPFactoryFromSignals("s", v, 0, nullptr, "", e, -1); }); }
  inline void cmp(char const *name, res const &a, res const &b) {
    double diff = -1; if(a.ok && b.ok && a.out == b.out && a.in == b.in) { diff = 0; for(int c = 0; c < a.out; ++c) for(size_t k = 0; k < a.v[c].size(); ++k) diff = std::max(diff, double(std::fabs(a.v[c][k] - b.v[c][k]))); }
    std::cout << name << ": box " << a.in << "->" << a.out << " sig " << b.in << "->" << b.out << (diff < 0 ? " DIFFERENT SHAPE" : " maxdiff=" + std::to_string(diff)) << a.err << b.err << std::endl; }

  inline void all() {
    auto R = [](double x) { return boxReal(x); }; auto S = [](double x) { return sigReal(x); };
    cmp("gain", box([&] { return boxMul(boxWire(), R(.5)); }), sig([&] { return tvec{ sigMul(sigInput(0), S(.5)) }; }));
    // x*0.8 + x*0.2 written the naive way: the Box version has two inputs.
    cmp("shared input, naive", box([&] { return boxAdd(boxMul(boxWire(), R(.8)), boxMul(boxWire(), R(.2))); }),
        sig([&] { auto x = sigInput(0); return tvec{ sigAdd(sigMul(x, S(.8)), sigMul(x, S(.2))) }; }));
    cmp("shared input, split", box([&] { return boxSplit(boxWire(), boxAdd(boxMul(boxWire(), R(.8)), boxMul(boxWire(), R(.2)))); }),
        sig([&] { auto x = sigInput(0); return tvec{ sigAdd(sigMul(x, S(.8)), sigMul(x, S(.2))) }; }));
    // y = x + 0.9 y'
    cmp("one-pole", box([&] { return boxRec(boxAdd(), boxMul(boxWire(), R(.9))); }),
        sig([&] { return tvec{ sigRecursion(sigAdd(sigInput(0), sigMul(sigSelf(), S(.9)))) }; }));
    // one-pole into one-pole
    cmp("two one-poles", box([&] { auto p = boxRec(boxAdd(), boxMul(boxWire(), R(.9))); return boxSeq(p, p); }),
        sig([&] { auto a = sigRecursion(sigAdd(sigInput(0), sigMul(sigSelf(), S(.9)))); return tvec{ sigRecursion(sigAdd(a, sigMul(sigSelf(), S(.9)))) }; }));
    // recursion inside a recursion: y = f(x + 0.5 y'), f a one-pole
    cmp("nested recursion", box([&] { auto p = boxRec(boxAdd(), boxMul(boxWire(), R(.3))); return boxRec(boxSeq(boxAdd(), p), boxMul(boxWire(), R(.5))); }),
        sig([&] { auto outer = sigMul(sigSelf(), S(.5)); (void)outer;
          // de Bruijn: inside the inner recursion the outer self can't be named with sigSelf().
          return tvec{ sigRecursion(sigRecursion(sigAdd(sigAdd(sigInput(0), sigMul(sigSelf(), S(.5))), sigMul(sigSelf(), S(.3))))) }; }));
    cmp("stereo swap", box([&] { return boxRoute(boxInt(2), boxInt(2), boxPar4(boxInt(1), boxInt(2), boxInt(2), boxInt(1))); }),
        sig([&] { return tvec{ sigInput(1), sigInput(0) }; }));
    // A library function applied to a computed signal.
    char const *av[] = { "-I", std::getenv("FAUST_LIBRARIES"), nullptr };
    auto lib = [&](std::string &e) { int i, o; return DSPToBoxes("l", "import(\"stdfaust.lib\"); process = fi.lowpass(2,1000);", 2, av, &i, &o, e); };
    std::string e;
    cmp("library filter after gain", box([&] { auto f = lib(e); return boxSeq(boxMul(boxWire(), R(.5)), f); }),
        // Signals: the imported box becomes signals over input 0; the gain can only go after it.
        sig([&] { auto f = lib(e); auto s = boxesToSignals(f, e); return tvec{ sigMul(s[0], S(.5)) }; }));
    std::cout << "lib err: [" << e << "]" << std::endl;
    // Two imports in one session, both used.
    cmp("two imports in one session", box([&] { auto a = lib(e); auto b = lib(e); return boxSeq(a, b); }), box([&] { auto a = lib(e); return boxSeq(a, a); }));
  }
  // Named-input expressions lowered to Boxes. Every expression is a box with
  // one input per variable in scope (n of them); operators split the scope.
  inline Box wires(int n) { Box b = boxWire(); for(int k = 1; k < n; ++k) b = boxPar(b, boxWire()); return b; }
  inline Box var(int i, int n) { Box b = nullptr; for(int k = 0; k < n; ++k) { Box w = k == i ? boxWire() : boxCut(); b = b ? boxPar(b, w) : w; } return b; }
  inline Box app2(Box f, Box a, Box b, int n) { return boxSeq(boxSplit(wires(n), boxPar(a, b)), f); }
  inline Box konst(double x, int n) { Box b = boxCut(); for(int k = 1; k < n; ++k) b = boxPar(b, boxCut()); return boxSeq(b, boxReal(x)); }
  // body has n+1 inputs; variable 0 is its own previous output.
  inline Box rec(Box body) { return boxRec(body, boxWire()); }

  inline void named() {
    auto R = [](double x) { return boxReal(x); };
    auto mulk = [&](Box a, double k) { return boxSeq(a, boxMul(boxWire(), R(k))); };
    // y = 0.6 z + 0.3 y'  where  z = x*0.5 + 0.4 z' + 0.2 y'  (inner loop uses the outer variable)
    auto lowered = box([&] {
      auto z = rec(app2(boxAdd(), app2(boxAdd(), mulk(var(2, 3), .5), mulk(var(0, 3), .4), 3), mulk(var(1, 3), .2), 3)); // scope: z' y' x -> y' x
      return rec(app2(boxAdd(), mulk(z, .6), mulk(var(0, 2), .3), 2)); });
    double z = 0, y = 0, worst = 0;
    for(int k = 0; k < 512; ++k) { double x = float((k % 37) - 18) / 18.f * .3f; double nz = x * .5 + .4 * z + .2 * y; double ny = .6 * nz + .3 * y; z = nz; y = ny;
      worst = std::max(worst, std::fabs(ny - (lowered.ok ? lowered.v[0][k] : 1e9))); }
    std::cout << "named nested recursion: " << lowered.in << "->" << lowered.out << " max error against hand loop=" << worst << lowered.err << std::endl;
    for(int depth : { 8, 12, 16, 20 }) {
      // x1 = sin(x0+x0), x2 = sin(x1+x1), ...: 2^depth paths, depth distinct nodes.
      auto t = std::chrono::steady_clock::now();
      auto r = box([&] { Box b = var(0, 1); for(int k = 0; k < depth; ++k) b = boxSeq(app2(boxAdd(), b, b, 1), boxSin()); return b; });
      std::cout << "sharing depth " << depth << ": ok=" << r.ok << " ms=" << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() << r.err << std::endl;
    }
    char const *av[] = { "-I", std::getenv("FAUST_LIBRARIES"), nullptr }; std::string e;
    auto lib = [&](char const *x) { int i, o; std::string s = std::string("import(\"stdfaust.lib\"); process = ") + x + ";"; return DSPToBoxes("l", s, 2, av, &i, &o, e); };
    // Library filter fed by a computed signal, cutoff also computed.
    auto a = box([&] { return boxSeq(boxSplit(wires(1), boxPar(boxSeq(var(0, 1), boxAdd(boxMul(boxWire(), R(100)), R(1000))), mulk(var(0, 1), .5))), lib("fi.lowpass(2)")); });
    auto b = box([&] { return lib("_ <: (*(100)+1000, *(0.5)) : fi.lowpass(2)"); });
    cmp("computed library arguments (vs Faust text)", a, b);
    std::cout << "lib err: [" << e << "]" << std::endl;
  }
}
