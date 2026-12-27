// Native resources and checks for cljn-faust.export. Embed the templates so
// exporting from an AOT program doesn't require the project source tree.
#pragma once

#include <cljn_faust/compiler.hpp>
#include <cljn_faust/instrument.hpp>

#include <fstream>

namespace cfaust
{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
  inline constexpr char base_text[] = {
#embed "export/base.hpp"
    , 0
  };
  inline constexpr char params_text[] = {
#embed "params.hpp"
    , 0
  };
  inline constexpr char instrument_text[] = {
#embed "instrument.hpp"
    , 0
  };
  inline constexpr char wav_text[] = {
#embed "export/wav_main.cpp"
    , 0
  };
  inline constexpr char clap_text[] = {
#embed "export/clap_main.cpp"
    , 0
  };
#pragma clang diagnostic pop

  // The C++ class of a box. libfaust can return an error message as if it were
  // source, with the error string empty, so check the type first and the result
  // after.
  inline std::string box_source(long long h)
  {
    box_arity(h, false);
    std::string err;
    std::string const src = createSourceFromBoxes(root_name, box_of(h), "cpp", 0, nullptr, err);
    if(!err.empty()) throw std::runtime_error(err);
    if(src.find("class mydsp") == std::string::npos)
      throw std::runtime_error("Faust gave no C++ code: " + src.substr(0, 500));
    return src;
  }

  // Construct the actual instrument so missing note controls fail before export.
  inline void check_instrument(long long trial, int notes)
  {
    auto const p = get_processor(trial);
    instrument const i{ [&] { return p->owner->instantiate(); }, 48000, notes };
  }

  inline void write_text(std::string const &path, std::string const &text)
  {
    std::ofstream o{ path };
    o << text;
    o.close();
    if(!o) throw std::runtime_error("can't write " + path);
  }
}
