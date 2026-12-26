// C++ side of cljn-faust.native-test.
#pragma once

#include <faust/dsp/interpreter-dsp.h>
#include <faust/dsp/libfaust-box.h>
#include <faust/dsp/llvm-dsp.h>

#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace cljn_faust_test
{
  // Renders one second; empty on failure.
  inline std::vector<float> render(::dsp *d)
  {
    int const n = 256;
    d->init(48000);
    if(d->getNumInputs() < 0 || d->getNumOutputs() < 1) return {};
    std::vector<std::vector<float>> in(d->getNumInputs(), std::vector<float>(n, 1.0f));
    std::vector<std::vector<float>> out(d->getNumOutputs(), std::vector<float>(n));
    std::vector<float *> ip, op;
    for(auto &v : in) ip.push_back(v.data());
    for(auto &v : out) op.push_back(v.data());
    std::vector<float> res;
    for(int b = 0; b < 188; ++b)
    {
      d->compute(n, ip.data(), op.data());
      res.insert(res.end(), out[0].begin(), out[0].end());
    }
    return res;
  }

  inline std::vector<float> render_source(char const *src, bool interp, std::string &err)
  {
    char const *av[] = { "-I", std::getenv("FAUST_LIBRARIES"), nullptr };
    int i = 0, o = 0;
    createLibContext();
    Box b = DSPToBoxes("t", src, 2, av, &i, &o, err);
    std::vector<float> res;
    if(interp)
    {
      auto *f = b ? createInterpreterDSPFactoryFromBoxes("t", b, 0, nullptr, err) : nullptr;
      destroyLibContext();
      if(!f) return res;
      ::dsp *d = f->createDSPInstance();
      res = render(d);
      delete d;
      deleteInterpreterDSPFactory(f);
    }
    else
    {
      auto *f = b ? createDSPFactoryFromBoxes("t", b, 0, nullptr, "", err, -1) : nullptr;
      destroyLibContext();
      if(!f) return res;
      ::dsp *d = f->createDSPInstance();
      res = render(d);
      delete d;
      deleteDSPFactory(f);
    }
    return res;
  }

  // Same non-silent output from the LLVM and interpreter backends?
  inline bool backends_agree(char const *src)
  {
    std::string err;
    auto const a = render_source(src, false, err);
    auto const b = render_source(src, true, err);
    if(a.empty() || a.size() != b.size()) return false;
    double peak = 0, diff = 0;
    for(size_t k = 0; k < a.size(); ++k)
    {
      if(!std::isfinite(a[k]) || !std::isfinite(b[k])) return false;
      peak = std::max(peak, double(std::fabs(a[k])));
      diff = std::max(diff, double(std::fabs(a[k] - b[k])));
    }
    return peak > 0.01 && diff < 1e-5;
  }

  // Constants of 1000 or more must have no digit grouping in generated code.
  inline bool large_constants_plain()
  {
    std::string err;
    createLibContext();
    Box b = boxDelay(boxWire(), boxInt(123456));
    std::string const s = createSourceFromBoxes("t", b, "cpp", 0, nullptr, err);
    destroyLibContext();
    return s.find("123456") != std::string::npos && s.find("123,456") == std::string::npos;
  }

  // An ill-typed graph must fail with a message.
  inline bool bad_graph_reports()
  {
    std::string err;
    createLibContext();
    Box b = boxSeq(boxPar(boxWire(), boxWire()), boxWire());
    auto *f = createDSPFactoryFromBoxes("t", b, 0, nullptr, "", err, -1);
    destroyLibContext();
    return !f && !err.empty();
  }

  inline bool grouping_locale()
  {
    return std::use_facet<std::numpunct<char>>(std::locale()).grouping() != "";
  }
}
