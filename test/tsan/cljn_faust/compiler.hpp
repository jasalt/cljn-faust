// Stands in for native/cljn_faust/compiler.hpp in the ThreadSanitizer test: the
// engine gets plain C++ sounds, because libfaust and its machine code aren't
// instrumented. Only what engine.hpp uses.
#pragma once

#include <cljn_faust/params.hpp>
#include <faust/dsp/dsp.h>

#include <atomic>
#include <functional>
#include <memory>
#include <stdexcept>
#include <vector>

namespace cfaust
{
  inline std::atomic<int> live_codes{ 0 };

  struct code
  {
    std::function<::dsp *()> make;
    explicit code(std::function<::dsp *()> f) : make{ std::move(f) } { ++live_codes; }
    ~code() { --live_codes; }
    ::dsp *instantiate() const { return make(); }
  };
  using code_ref = std::shared_ptr<code const>;

  struct processor { code_ref owner; };
  inline std::vector<std::shared_ptr<processor>> processors; // filled before any thread starts
  inline std::shared_ptr<processor> get_processor(long long id) { return processors.at(size_t(id)); }
}
