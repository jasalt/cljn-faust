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

  // Samples of a stereo float WAV written by clap_host.
  inline std::vector<float> wav;
  inline int load_wav(std::string const &path)
  {
    std::string const s = slurp(path);
    if(s.size() < 44) throw std::runtime_error("no WAV: " + path);
    wav.resize((s.size() - 44) / 4);
    std::memcpy(wav.data(), s.data() + 44, wav.size() * 4);
    return int(wav.size() / 2);
  }
  inline double wav_at(int channel, int frame) { return wav.at(size_t(frame) * 2 + channel); }

  // Largest difference between the loaded WAV and the last render of a
  // processor; mono processors are on both sides.
  inline double stereo_difference(long long id)
  {
    auto const p = cfaust::get_processor(id);
    size_t const frames = p->rendered_frames, channels = p->rendered.size() / frames;
    if(wav.size() != frames * 2) throw std::runtime_error("wrong WAV size");
    double worst = 0;
    for(size_t i = 0; i < wav.size(); ++i)
    {
      double const d = std::fabs(double(wav[i]) - p->rendered[std::min(i % 2, channels - 1) * frames + i / 2]);
      if(!(d <= worst)) worst = d;
    }
    return worst;
  }
}
