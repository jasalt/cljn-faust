// ClojureNative sets the global C++ locale from the environment. Faust formats
// numbers with C++ streams, so under en_US.UTF-8 it writes 4096 as "4,096" and
// produces broken code. See docs/adr/2026-12-27-classic-locale-for-libfaust.md.
#pragma once

#include <locale>

namespace cfaust
{
  // Replaces only the numeric facets of the global C++ locale; UTF-8 handling
  // stays. The result is an unnamed locale, so std::locale::global leaves the
  // C locale alone. Cheap when already done.
  inline void use_classic_numbers()
  {
    std::locale const now;
    auto const &np = std::use_facet<std::numpunct<char>>(now);
    if(np.grouping().empty() && np.decimal_point() == '.') return;
    std::locale::global(std::locale(now, std::locale::classic(), std::locale::numeric));
  }
}
