// For record_test.jank.
#pragma once

#include <cljn_faust/engine.hpp>
#include <cljn_faust/export_check.hpp>
namespace cfaust_test
{
  // Frames that don't follow the one before by exactly 1/2^24, after the first
  // nonzero one: a counting signal without gaps gives 0.
  inline int gaps()
  {
    int n = 0;
    for(size_t i = 2; i < wav.size(); i += 2)
      if(wav[i - 2] > 0 && wav[i] - wav[i - 2] != 1.0f / 16777216.0f) ++n;
    return n;
  }
}
