// For record_test.jank.
#pragma once

#include <cljn_faust/engine.hpp>
#include <cljn_faust/export_check.hpp>
#include <cljn_faust/timer.hpp>
#include <filesystem>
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
  inline int header_int(std::string const &path, int at)
  {
    std::uint32_t v;
    std::memcpy(&v, slurp(path).substr(size_t(at), 4).data(), 4);
    return int(v);
  }
  inline void make_dir(std::string const &d) { std::filesystem::create_directories(d); }
  inline void remove_file(std::string const &p) { std::filesystem::remove(p); }
}
