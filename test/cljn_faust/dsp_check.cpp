// Uses three headers from write-dsp! in one program, for export-test. Built
// twice: with SECOND_FILE it only makes the double precision class, to show
// that two source files can include the same headers.
//   dsp <0|1|2> <file>   renders 2 s, with inputs held at 0.25
#include "one.hpp"
#include "three.hpp"
#include "two.hpp"

#ifdef SECOND_FILE
dsp *make_second() { return new two::inner::sound; }
#else
#include <fstream>
#include <memory>

dsp *make_second();

int main(int argc, char **argv)
{
  if(argc != 3) return 2;
  int const which = std::atoi(argv[1]), frames = 96000;
  std::unique_ptr<dsp> d;
  if(which == 0) d.reset(new one::sound);
  else if(which == 1) d.reset(make_second());
  else d.reset(new hosted);
  d->init(48000);
  std::vector<float> in(frames, 0.25f), out(frames);
  float *ins[] = { in.data() }, *outs[] = { out.data() };
  d->compute(frames, ins, outs);
  if(which == 2)
    for(float x : out)
      if(x != 0.5f) return 1;
  // Where wav_difference expects samples; the header isn't read.
  std::ofstream f{ argv[2], std::ios::binary };
  f << std::string(44, ' ');
  f.write(reinterpret_cast<char const *>(out.data()), frames * 4);
  return f.good() ? 0 : 1;
}
#endif
