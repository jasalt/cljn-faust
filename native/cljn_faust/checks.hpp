// Checks on values that come from ClojureNative, whose integers have 64 bits.
#pragma once

#include <stdexcept>
#include <string>
#include <utility>

namespace cfaust
{
  // Throws if v doesn't fit, where a plain conversion would silently change it.
  [[nodiscard]] inline int to_int(long long v, char const *what)
  {
    if(!std::in_range<int>(v)) throw std::runtime_error(std::string(what) + " is out of range");
    return static_cast<int>(v);
  }
}
