// libfaust under a global C++ locale that groups digits, like en_US.UTF-8.
// The locale is made here, so none needs to be installed.
#include <faust/dsp/libfaust-box.h>
#include <faust/dsp/llvm-dsp.h>

#include <iostream>
#include <locale>
#include <sstream>
#include <string>

struct grouping : std::numpunct<char>
{
  char do_thousands_sep() const override { return ','; }
  std::string do_grouping() const override { return "\3"; }
};

int main(int argc, char **argv)
{
  std::string const mode = argc > 1 ? argv[1] : "";
  if(mode.find("group") != std::string::npos)
    std::locale::global(std::locale(std::locale::classic(), new grouping));

  std::string const code = "process = @(3000);";
  std::string err;
  if(mode.find("llvm") == std::string::npos)
  {
    createLibContext();
    int in = 0, out = 0;
    Box const b = DSPToBoxes("t", code, 0, nullptr, &in, &out, err);
    std::istringstream src(createSourceFromBoxes("t", b, "cpp", 0, nullptr, err));
    destroyLibContext();
    for(std::string line; std::getline(src, line);)
      if(line.find("for (int l") != std::string::npos || line.find("float fVec") != std::string::npos
         || line.find("fVec0[") != std::string::npos)
        std::cout << line << "\n";
    std::cout << err;
    return 0;
  }
  llvm_dsp_factory *f = createDSPFactoryFromString("t", code, 0, nullptr, "", err, -1);
  if(!f) { std::cout << "no factory: " << err << "\n"; return 1; }
  dsp *d = f->createDSPInstance();
  std::cout << "inputs " << d->getNumInputs() << ", outputs " << d->getNumOutputs() << std::endl;
  d->init(48000);
  std::cout << "init done" << std::endl;
  delete d;
  deleteDSPFactory(f);
}
