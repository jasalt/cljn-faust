#pragma once
#include <cljn_faust/compiler.hpp>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

namespace cfaust_test
{
  inline int shell(std::string const &command) { return std::system(command.c_str()); }

  inline std::string slurp(std::string const &path)
  {
    std::ifstream f{ path, std::ios::binary };
    return { std::istreambuf_iterator<char>(f), {} };
  }

  // Largest difference between a WAV from an exported program and the last
  // render of a processor. Throws if their sizes differ.
  inline double wav_difference(std::string const &path, long long id)
  {
    auto const p = cfaust::get_processor(id);
    std::string const s = slurp(path);
    size_t const total = p->rendered.size(), frames = p->rendered_frames, channels = total / frames;
    if(s.size() != 44 + total * 4) throw std::runtime_error("wrong WAV size: " + std::to_string(s.size()));
    double worst = 0;
    for(size_t i = 0; i < total; ++i)
    {
      float v;
      std::memcpy(&v, s.data() + 44 + i * 4, 4);
      double const d = std::fabs(double(v) - p->rendered[(i % channels) * frames + i / channels]);
      if(!(d <= worst)) worst = d; // also catches NaN
    }
    return worst;
  }
}
