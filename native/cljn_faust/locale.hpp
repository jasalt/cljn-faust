// ClojureNative sets the global C++ locale from the environment. Faust formats
// numbers with C++ streams, so under en_US.UTF-8 it writes 4096 as "4,096" and
// produces broken code. See docs/adr/2026-12-27-classic-locale-for-libfaust.md.
#pragma once

#include <locale>

namespace cljn_faust
{
  // Call before any libfaust call. Changes the locale of the whole process.
  inline void use_classic_locale()
  {
    std::locale::global(std::locale::classic());
  }
}
