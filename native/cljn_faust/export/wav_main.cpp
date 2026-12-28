// The main of an exported program.
#include <cstdlib>
#include <fstream>
#include <iostream>

struct licences : Meta
{
  void declare(char const *key, char const *value) override
  {
    std::string const k{ key };
    if(k.find("licen") != std::string::npos || k.find("copyright") != std::string::npos)
      std::cout << "  " << k << ": " << value << "\n";
  }
};

static void put(std::ostream &o, uint32_t v, int bytes)
{
  for(int i = 0; i < bytes; ++i) o.put(char((v >> (8 * i)) & 255));
}

static int fail(std::string const &message)
{
  std::cerr << message << "\n";
  return 2;
}

int main(int argc, char **argv)
{
  constexpr int rate = 48000, block = 256;
  mydsp synth;
  synth.init(rate);
  cfaust::param_collector ui;
  synth.buildUserInterface(&ui);

  if(argc == 2 && std::string(argv[1]) == "--info")
  {
    std::cout << "parameters: name, start, lowest, highest\n";
    for(auto const &p : ui.params) std::cout << "  " << p->path << " " << p->init << " " << p->lo << " " << p->hi << "\n";
    std::cout << "licences and copyright\n";
    licences l;
    synth.metadata(&l);
    return 0;
  }
  if(argc < 3) return fail(std::string("usage: ") + argv[0] + " out.wav seconds [name=value ...]\n       " + argv[0] + " --info");

  char *end = nullptr;
  double const seconds = std::strtod(argv[2], &end);
  if(*end || !(seconds > 0 && seconds <= 3600)) return fail("seconds must be a number up to 3600");
  for(int i = 3; i < argc; ++i)
  {
    std::string const arg{ argv[i] };
    auto const eq = arg.rfind('=');
    if(eq == std::string::npos) return fail("not name=value: " + arg);
    std::string const name = arg.substr(0, eq), text = arg.substr(eq + 1);
    float const v = std::strtof(text.c_str(), &end);
    if(text.empty() || *end || !std::isfinite(v)) return fail("not a number: " + arg);
    std::vector<cfaust::param *> found;
    for(auto &p : ui.params) if(p->path == name) found.push_back(p.get());
    if(found.empty())
      for(auto &p : ui.params) if(p->label == name) found.push_back(p.get());
    if(found.empty()) return fail("no parameter named " + name + "; see --info");
    for(auto *p : found)
      if(p->path != found[0]->path) return fail("ambiguous parameter " + name + "; see --info");
    for(auto *p : found) *p->zone = std::clamp(v, p->lo, p->hi);
  }

  int const channels = synth.getNumOutputs();
  uint32_t const frames = uint32_t(seconds * rate);
  uint64_t const size = uint64_t(frames) * channels * 4;
  if(size > 4000000000ull) return fail("too long for a WAV file");
  std::ofstream o{ argv[1], std::ios::binary };
  o << "RIFF"; put(o, uint32_t(36 + size), 4); o << "WAVEfmt ";
  put(o, 16, 4); put(o, 3, 2); put(o, channels, 2); put(o, rate, 4);
  put(o, uint32_t(rate) * channels * 4, 4); put(o, channels * 4, 2); put(o, 32, 2);
  o << "data"; put(o, uint32_t(size), 4);

  std::vector<std::vector<float>> in(synth.getNumInputs(), std::vector<float>(block)), out(channels, std::vector<float>(block));
  std::vector<float *> ip, op;
  for(auto &v : in) ip.push_back(v.data());
  for(auto &v : out) op.push_back(v.data());
  std::vector<float> both(size_t(block) * channels);
  for(uint32_t at = 0; at < frames; at += block)
  {
    int const n = int(std::min<uint32_t>(block, frames - at));
    synth.compute(n, ip.data(), op.data());
    for(int i = 0; i < n; ++i)
      for(int c = 0; c < channels; ++c) both[size_t(i) * channels + c] = out[c][i];
    o.write(reinterpret_cast<char const *>(both.data()), std::streamsize(n) * channels * 4);
  }
  o.close();
  return o ? 0 : fail(std::string("can't write ") + argv[1]);
}
