// Millisecond timer for tests.
#pragma once

#include <chrono>

namespace cfaust_test
{
  inline std::chrono::steady_clock::time_point started;
  inline void tic() { started = std::chrono::steady_clock::now(); }
  inline double toc()
  {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  }
}
