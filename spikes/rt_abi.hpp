// Entry points for kernels written in ClojureNative. Control thread only.
#pragma once
#include "rt_kernels.hpp"
#include <jank/runtime/obj/jit_function.hpp>
#include <dlfcn.h>

namespace rt_abi
{
  // How the plain defn gets native arguments: its own can only be objects.
  struct call_args
  {
    float const *a, *b;
    int n;
    float result;
  };
  inline call_args args;

  using object_fn = jank::runtime::object_ref (*)(jank::runtime::object_ref);
  inline object_fn pinned{};

  // Call the var once first: a lazy JIT function has no code until then.
  // Returns false if there is still no plain compiled function behind it.
  inline bool pin(jank::runtime::object_ref const f)
  {
    if(f.get_type() != jank::runtime::object_type::jit_function) return false;
    pinned = jank::runtime::expect_object<jank::runtime::obj::jit_function>(f)->arity_0;
    return pinned != nullptr;
  }

  // A typed entry around the object ABI. Not reentrant, because of args.
  inline float object_entry(float const *a, float const *b, int n)
  {
    args = { a, b, n, 0 };
    pinned({});
    return args.result;
  }

  // The machine code at p, for objdump: JIT code is in no file. Read through
  // /proc, as the bytes after a function may not be mapped.
  inline void dump(char const *name, void const *p, std::string const &path)
  {
    std::vector<char> code(4096);
    std::ifstream mem("/proc/self/mem", std::ios::binary);
    mem.seekg(reinterpret_cast<std::uintptr_t>(p));
    mem.read(code.data(), code.size());
    code.resize(mem.gcount());
    std::ofstream(path + "/" + name + ".bin", std::ios::binary).write(code.data(), code.size());
    std::printf("{:entry :%s :address \"%p\" :bytes %zu}\n", name, p, code.size());
  }

  // JIT code calls through a table: "lea -7(%rip)" plus the first movabs is
  // its base, and later small movabs constants are offsets into it. Prints
  // what the slots hold; not a disassembler, so check against objdump.
  inline void slots(char const *name, void const *p, std::size_t size)
  {
    auto const *c = static_cast<unsigned char const *>(p);
    std::uintptr_t here = 0, table = 0;
    for(std::size_t i = 0; i + 10 <= size; ++i) // size 0: nothing
    {
      std::int64_t v;
      if(!here && c[i] == 0x48 && c[i+1] == 0x8d && !std::memcmp(c + i + 3, "\xf9\xff\xff\xff", 4))
        here = reinterpret_cast<std::uintptr_t>(c + i);
      if(!here || (c[i] != 0x48 && c[i] != 0x49) || c[i+1] < 0xb8 || c[i+1] > 0xbf) continue;
      std::memcpy(&v, c + i + 2, sizeof v);
      if(!table) table = here + v;
      else if(v >= 0 && v < 4096 && v % 8 == 0)
      {
        void *target;
        std::memcpy(&target, reinterpret_cast<void const *>(table + v), sizeof target);
        Dl_info info{};
        bool const exact = dladdr(target, &info) && info.dli_saddr == target;
        std::printf("{:entry :%s :at \"%zx\" :slot \"%llx\" :target \"%p\" :symbol \"%s\"}\n", name, i,
                    static_cast<long long>(v), target, exact ? info.dli_sname : "?");
      }
      i += 9;
    }
  }

  // Sizes in bytes, from objdump, to also print the JIT call slots; else 0.
  inline void run(rt_probe::score_fn typed, std::string const &dir, int object_size, int typed_size)
  {
    using namespace rt_probe;
    cfaust::flush_denormals const ftz;
    std::vector<float> lead(cfaust::lead_frames);
    std::uint32_t seed = 42;
    for(auto &x : lead) x = next(seed);
    auto const *p = lead.data();
    struct { char const *name; score_fn f; } const all[] = {
      { "cpp", &rt_probe::old_likeness }, { "object", &object_entry }, { "typed", typed } };
    for(auto const &k : all)
      for(int n : { 256, 1024 })
      {
        check_scores(k.f, n);
        int differ = 0;
        float most = 0;
        for(int i = 0; i < 1024; ++i)
        {
          float const want = rt_probe::old_likeness(p, p + i, n), got = k.f(p, p + i, n);
          differ += want != got;
          most = std::max(most, std::fabs(want - got));
        }
        require(most <= 1e-5f, "score too far from the C++ one");
        std::printf("{:entry :%s :n %d :scores 1024 :differ %d :largest %g}\n", k.name, n, differ, most);
      }
    // Rotate the order, so no version always runs first.
    for(int round = 0; round < 5; ++round)
      for(int j = 0; j < 3; ++j)
      {
        auto const &k = all[(round + j) % 3];
        score_fn volatile f = k.f;
        for(int n : { 256, 1024 })
          measure(k.name, n, 100000, [&](int i) { return f(p, p + 1 + (i & 1023), n); });
      }
    dump("object", reinterpret_cast<void const *>(pinned), dir);
    dump("typed", reinterpret_cast<void const *>(typed), dir);
    slots("object", reinterpret_cast<void const *>(pinned), object_size);
    slots("typed", reinterpret_cast<void const *>(typed), typed_size);
  }
}
