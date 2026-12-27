// For angles.jank.
#pragma once

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <unistd.h>
#include <locale>
#include <faust/dsp/libfaust-box.h>
#include <faust/dsp/llvm-dsp.h>
#include <faust/dsp/interpreter-dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>

namespace fy {
  using clk = std::chrono::steady_clock;
  inline double ms(clk::time_point a) { return std::chrono::duration<double, std::milli>(clk::now() - a).count(); }
  inline double rss() { std::ifstream f("/proc/self/statm"); long a, b; f >> a >> b; return b * double(sysconf(_SC_PAGESIZE)) / 1048576.0; }
  inline std::vector<float> ref;
  inline void classic() { std::cout << "cpp locale was: " << std::locale().name() << std::endl; std::locale::global(std::locale::classic()); }

  inline void render(char const *tag, ::dsp *d, double tc) {
    d->init(48000);
    int const n = 256, blocks = 1875; // 10 s
    int const ni = d->getNumInputs(), no = d->getNumOutputs();
    std::vector<std::vector<float>> i(ni, std::vector<float>(n, 0.f)), o(no, std::vector<float>(n));
    std::vector<float*> ip, op; for(auto &v : i) ip.push_back(v.data()); for(auto &v : o) op.push_back(v.data());
    std::vector<float> first; auto t = clk::now();
    for(int b = 0; b < blocks; ++b) { d->compute(n, ip.data(), op.data()); if(b < 188) first.insert(first.end(), o[0].begin(), o[0].end()); }
    double tr = ms(t), peak = 0, diff = 0;
    if(ref.empty()) ref = first;
    for(size_t k = 0; k < first.size(); ++k) { peak = std::max(peak, double(std::fabs(first[k]))); diff = std::max(diff, double(std::fabs(first[k] - ref[k]))); }
    std::cout << tag << " in=" << ni << " out=" << no << " compile_ms=" << tc << " render10s_ms=" << tr
              << " peak=" << peak << " maxdiff_1s=" << diff << std::endl;
  }

  inline char const *synth = "import(\"stdfaust.lib\"); f=hslider(\"freq\",110,20,2000,0.01); c=hslider(\"cutoff\",1200,50,8000,1):si.smoo;"
    "process = os.sawtooth(f)+os.sawtooth(f*1.01)+os.sawtooth(f*0.99) : fi.resonlp(c,3,0.3) <: dm.zita_light;";
  inline char const *av[] = { "-I", std::getenv("FAUST_LIBRARIES"), nullptr };

  inline Box load(std::string &err) { int i = 0, o = 0; return DSPToBoxes("synth", synth, 2, av, &i, &o, err); }

  inline void factory(bool interp) {
    std::string err; auto t = clk::now(); createLibContext();
    Box b = load(err); double tp = ms(t);
    if(!b) { std::cout << "parse failed " << err << std::endl; destroyLibContext(); return; }
    dsp_factory *f = interp ? static_cast<dsp_factory*>(createInterpreterDSPFactoryFromBoxes("s", b, 0, nullptr, err))
                            : static_cast<dsp_factory*>(createDSPFactoryFromBoxes("s", b, 0, nullptr, "", err, -1));
    destroyLibContext(); double tc = ms(t);
    if(!f) { std::cout << "factory failed " << err << std::endl; return; }
    std::cout << "  parse_ms=" << tp << std::endl;
    ::dsp *d = f->createDSPInstance(); render(interp ? "interp" : "llvm", d, tc); delete d;
    if(interp) deleteInterpreterDSPFactory(static_cast<interpreter_dsp_factory*>(f)); else deleteDSPFactory(static_cast<llvm_dsp_factory*>(f));
  }

  inline std::string source(char const *cls) {
    std::string err; createLibContext(); Box b = load(err);
    char const *a[] = { "-cn", cls, nullptr };
    std::string s = b ? createSourceFromBoxes("s", b, "cpp", 2, a, err) : err;
    destroyLibContext(); return s;
  }
  inline clk::time_point t0; inline void tic() { t0 = clk::now(); } inline double toc() { return ms(t0); }

  inline void churn(int n) {
    double r0 = rss(); auto t = clk::now();
    for(int k = 0; k < n; ++k) { std::string err; createLibContext();
      Box b = boxMul(boxWire(), boxReal(0.001 * (k + 1)));
      auto *f = createDSPFactoryFromBoxes("c", b, 0, nullptr, "", err, -1); destroyLibContext();
      auto *d = f->createDSPInstance(); d->init(48000); delete d; deleteDSPFactory(f); }
    std::cout << "churn n=" << n << " rss_growth_mb=" << rss() - r0 << " ms_each=" << ms(t) / n << std::endl;
  }
  // direct-interop helpers
  inline ::dsp *direct(Box b) { std::string err; auto *f = createDSPFactoryFromBoxes("d", b, 0, nullptr, "", err, -1);
    if(!f) { std::cout << err << std::endl; return nullptr; } return f->createDSPInstance(); }
  inline float one(::dsp *d) { d->init(48000); float i[4] = {1,1,1,1}, o[4]; float *ip[] = {i}, *op[] = {o}; d->compute(4, ip, op); return o[3]; }
}
