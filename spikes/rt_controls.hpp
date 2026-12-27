// Deliberately unsafe probe targets. Only call on the registered main thread.
#pragma once
#include <cstdlib>
#include <new>
#include <mutex>
#include <gc/gc.h>
#include <jank/runtime/core.hpp>

namespace rt_controls
{
  inline void *volatile sink;
  inline std::mutex lock;

  // Keep the calls visible in optimised AOT disassembly.
  [[gnu::noinline]] inline void positive()
  {
    sink = std::malloc(64);
    std::free(sink);
    sink = ::operator new(64);
    ::operator delete(sink);
    sink = GC_malloc(64);
    GC_free(sink);
    sink = nullptr;
    std::lock_guard<std::mutex> guard{ lock };
    (void)jank::runtime::current_time();
  }
}
