// Timer and sleep for tests.
#pragma once

#include <chrono>
#include <thread>

namespace cfaust_test
{
  inline std::chrono::steady_clock::time_point started;
  inline void tic() { started = std::chrono::steady_clock::now(); }
  inline void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
  inline double toc()
  {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  }
}
