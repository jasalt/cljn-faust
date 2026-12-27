// What the window needs from C.
#pragma once

#include <chrono>
#include <clocale>
#include <thread>
namespace cfaust
{
  inline void classic_c_numbers() { std::setlocale(LC_NUMERIC, "C"); }
  inline void sleep_10_ms() { std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
}
