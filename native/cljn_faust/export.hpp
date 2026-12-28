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
  inline constexpr char guarded_text[] = {
#embed "export/guarded.hpp"
    , 0
  };
  inline constexpr char clap_text[] = {
#embed "export/clap_main.cpp"
    , 0
  };
  inline constexpr char gui_text[] = {
#embed "gui/window.hpp"
    ,
#embed "gui/panel.hpp"
    ,
#embed "export/clap_gui.hpp"
    , 0
  };
#pragma clang diagnostic pop

  // The C++ class of a box, by default as our own templates expect it. ns may be
  // empty. dbl calculates in double; samples and controls stay float.
  // libfaust can return an error message as if it were source, with the error
  // string empty, so check the type first and the result after.
  inline std::string dsp_source(long long h, std::string const &cls, std::string const &base,
                                std::string const &ns, bool dbl)
  {
    box_arity(h, false);
    std::string err;
    std::vector<char const *> args{ "-cn", cls.c_str(), "-scn", base.c_str() };
    if(!ns.empty()) args.insert(args.end(), { "-ns", ns.c_str() });
    if(dbl) args.push_back("-double");
    int const count = int(args.size());
    args.push_back(nullptr);
    std::string const src = createSourceFromBoxes(root_name, box_of(h), "cpp", count, args.data(), err);
    if(!err.empty()) throw std::runtime_error(err);
    if(src.find("class " + cls + " ") == std::string::npos)
      throw std::runtime_error("Faust gave no C++ code: " + src.substr(0, 500));
    return src;
  }
  inline std::string box_source(long long h) { return dsp_source(h, "mydsp", "dsp", "", false); }

  // Construct the actual instrument so missing note controls fail before export.
  inline void check_instrument(long long trial, long long notes)
  {
    auto const p = get_processor(trial);
    instrument const i{ [&] { return p->owner->instantiate(); }, 48000, to_int(notes, "the note count") };
  }

  inline void write_text(std::string const &path, std::string const &text)
  {
    refuse_nul(path, "the path");
    std::ofstream o{ path };
    o << text;
    o.close();
    if(!o) throw std::runtime_error("can't write " + path);
  }
}
