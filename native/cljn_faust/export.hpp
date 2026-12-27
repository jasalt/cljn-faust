// Writes a graph as one C++17 file: a program that renders a WAV, or a CLAP
// plugin. The file holds the code Faust generates and the text of the files
// embedded below, so it needs neither Faust nor this project.
#pragma once

#include <cljn_faust/compiler.hpp>
#include <cljn_faust/instrument.hpp>

#include <fstream>
#include <sstream>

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

  // The text of a header, without what refers to files the export doesn't have.
  inline std::string part(char const *text)
  {
    std::istringstream in{ text };
    std::string out, line;
    while(std::getline(in, line))
      if(line != "#pragma once" && line.rfind("#include <faust/", 0) != 0 && line.rfind("#include <cljn_faust/", 0) != 0)
        out += line + "\n";
    return out + "\n";
  }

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

  inline void write_text(std::string const &path, std::string const &text)
  {
    std::ofstream o{ path };
    o << text;
    o.close();
    if(!o) throw std::runtime_error("can't write " + path);
  }

  inline void write_program(long long h, std::string const &path)
  {
    write_text(path,
               "// Made by cljn-faust. Build: c++ -O2 -std=c++17 <this file> -o synth\n"
               "// Run ./synth --info for parameters and the licences of the Faust library code.\n"
                 + part(base_text) + part(params_text) + box_source(h) + "\n" + part(wav_text));
  }

  inline std::string quoted(std::string const &s)
  {
    std::string r = "\"";
    for(char const c : s)
      if(static_cast<unsigned char>(c) >= 32 && c != '"' && c != '\\') r += c;
    return r + "\"";
  }

  inline void write_plugin(long long h, std::string const &path, std::string const &name, std::string const &id, int notes)
  {
    if(notes < 0 || notes > 64) throw std::runtime_error("0 to 64 notes can sound at once");
    std::string const src = box_source(h);
    // Try the sound here, so that a missing gate is an error now, not in a host.
    long long const trial = compile_box(h, true);
    bool effect = false;
    try
    {
      auto const p = get_processor(trial);
      instrument const i{ [&] { return p->owner->instantiate(); }, 48000, notes };
      effect = notes == 0 && !i.in.empty();
    }
    catch(...)
    {
      free_processor(trial);
      throw;
    }
    free_processor(trial);
    write_text(path,
               "// Made by cljn-faust. Needs the CLAP headers, https://github.com/free-audio/clap. Build:\n"
               "// c++ -O2 -std=c++17 -shared -fPIC -fvisibility=hidden -I clap/include <this file> -o synth.clap\n"
               "// Licences of the Faust library code are in the declare(...) lines below.\n"
                 + part(base_text) + part(params_text) + part(instrument_text) + src
                 + "\nstatic constexpr char const *plugin_name = " + quoted(name) + ";\n"
                 + "static constexpr char const *plugin_id = " + quoted(id) + ";\n"
                 + "static constexpr int note_count = " + std::to_string(notes) + ";\n"
                 + "static constexpr bool plugin_is_effect = " + (effect ? "true" : "false") + ";\n\n"
                 + part(clap_text));
  }
}
