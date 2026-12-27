// For ui_test.jank.
#pragma once

#include <cljn_faust/timer.hpp>
#include <clocale>
namespace cfaust_test { inline std::string decimal_point() { return std::localeconv()->decimal_point; } }
