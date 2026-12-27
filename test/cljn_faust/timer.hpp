// Timer, sleep and memory use for tests and benchmarks.
#pragma once

#include <chrono>
#include <cstdio>
#include <thread>

#include <unistd.h>

namespace cfaust_test
{
  inline std::chrono::steady_clock::time_point started;
  inline void tic() { started = std::chrono::steady_clock::now(); }
  inline void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
  inline double toc()
  {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  }

  // Resident memory in MB (Linux only; 0 elsewhere).
  inline double rss_mb()
  {
    long total = 0, resident = 0;
    if(FILE *f = std::fopen("/proc/self/statm", "r"))
    {
      if(std::fscanf(f, "%ld %ld", &total, &resident) != 2) resident = 0;
      std::fclose(f);
    }
    return double(resident) * double(sysconf(_SC_PAGESIZE)) / 1048576.0;
  }
}
