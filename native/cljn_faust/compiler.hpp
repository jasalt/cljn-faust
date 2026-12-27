// The libfaust compiler session and compiled processors.
//
// The namespace is cfaust, not cljn_faust: ClojureNative generates C++ namespaces
// such as cljn_faust::session from Clojure ones, and AOT builds would clash.
//
// libfaust keeps one global context, and every Box belongs to it. A session
// holds a lock for the life of one context, so only one thread builds or
// compiles at a time. Boxes are handed out as integer handles that carry the
// session's number: a handle kept too long throws instead of dangling.
//
// Processors are independent of sessions. The registry shares ownership with
// whoever is running one, so freeing an id never pulls code from under it.
#pragma once

#include <cljn_faust/locale.hpp>
#include <cljn_faust/params.hpp>

#include <faust/dsp/interpreter-dsp.h>
#include <faust/dsp/libfaust-box.h>
#include <faust/dsp/llvm-dsp.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace cfaust
{
  // ---- processors -------------------------------------------------------------

  inline std::atomic<int> live_codes{ 0 };
  inline int live_code_count() { return live_codes.load(); }

  // Compiled code: one libfaust factory. Shared by every instance made from it.
  struct code
  {
    llvm_dsp_factory *llvm{ nullptr };
    interpreter_dsp_factory *interp{ nullptr };

    code(llvm_dsp_factory *l, interpreter_dsp_factory *i) : llvm{ l }, interp{ i } { ++live_codes; }
    code(code const &) = delete;
    code &operator=(code const &) = delete;

    // Creating instances and freeing code take libfaust's API lock, so neither
    // may happen on the audio thread.
    ::dsp *instantiate() const
    {
      return llvm ? static_cast<::dsp *>(llvm->createDSPInstance()) : interp->createDSPInstance();
    }
    ~code()
    {
      if(llvm) deleteDSPFactory(llvm);
      if(interp) deleteInterpreterDSPFactory(interp);
      --live_codes;
    }
  };
  using code_ref = std::shared_ptr<code const>;

  // Code plus one instance with its own state, for offline use.
  struct processor
  {
    code_ref owner; // must outlive the instance
    ::dsp *instance{ nullptr };

    // Last offline render. Kept here because a thread_local with a destructor
    // in JIT-compiled code crashes ClojureNative at exit (docs/gotchas.md).
    int rendered_frames{ 0 };
    std::vector<float> rendered;

    explicit processor(code_ref c) : owner{ std::move(c) }, instance{ owner->instantiate() } {}
    processor(processor const &) = delete;
    processor &operator=(processor const &) = delete;
    ~processor() { delete instance; }
  };

  using processor_ref = std::shared_ptr<processor>;

  struct processor_registry
  {
    std::mutex m;
    std::map<long long, processor_ref> items;
    long long next{ 1 };
  };
  inline processor_registry processors;

  inline long long add_processor(processor_ref p)
  {
    std::lock_guard<std::mutex> const l{ processors.m };
    processors.items[processors.next] = std::move(p);
    return processors.next++;
  }

  inline processor_ref get_processor(long long id)
  {
    std::lock_guard<std::mutex> const l{ processors.m };
    auto const it = processors.items.find(id);
    if(it == processors.items.end()) throw std::runtime_error("no such processor (already freed?)");
    return it->second;
  }

  // Returns false if the id is unknown, so freeing twice is harmless.
  inline bool free_processor(long long id)
  {
    processor_ref p; // destroyed after the registry lock is released
    std::lock_guard<std::mutex> const l{ processors.m };
    auto const it = processors.items.find(id);
    if(it == processors.items.end()) return false;
    p = std::move(it->second);
    processors.items.erase(it);
    return true;
  }

  // A new processor with fresh state, sharing the code of `id`. Returns 0 if
  // `id` is gone.
  inline long long copy_processor(long long id)
  {
    code_ref c;
    {
      std::lock_guard<std::mutex> const l{ processors.m };
      auto const it = processors.items.find(id);
      if(it == processors.items.end()) return 0;
      c = it->second->owner;
    }
    return add_processor(std::make_shared<processor>(std::move(c)));
  }

  inline int processor_inputs(long long id) { return get_processor(id)->instance->getNumInputs(); }
  inline int processor_outputs(long long id) { return get_processor(id)->instance->getNumOutputs(); }
  inline void init_processor(long long id, int sr) { get_processor(id)->instance->init(sr); }

  // ---- session ----------------------------------------------------------------

  struct session_state
  {
    std::mutex m;
    std::atomic<std::thread::id> owner{};
    long long number{ 0 };
    std::vector<Box> boxes;
  };
  inline session_state session;

  constexpr long long handle_span = 1 << 24;

  inline void require_session()
  {
    if(session.owner.load() != std::this_thread::get_id())
      throw std::runtime_error("no Faust compiler session on this thread");
  }

  inline void begin_session()
  {
    if(session.owner.load() == std::this_thread::get_id())
      throw std::runtime_error("Faust compiler sessions can't be nested");
    std::unique_lock<std::mutex> l{ session.m };
    use_classic_numbers();
    session.boxes.clear();
    createLibContext();
    ++session.number;
    session.owner.store(std::this_thread::get_id());
    l.release(); // stays locked until end_session
  }

  inline void end_session()
  {
    require_session();
    session.boxes.clear();
    destroyLibContext();
    session.owner.store(std::thread::id{});
    session.m.unlock();
  }

  inline long long keep(Box b)
  {
    if(!b) throw std::runtime_error("libfaust returned no box");
    session.boxes.push_back(b);
    return session.number * handle_span + static_cast<long long>(session.boxes.size()) - 1;
  }

  inline Box box_of(long long h)
  {
    require_session();
    long long const i = h % handle_span;
    if(h / handle_span != session.number || i < 0 || i >= static_cast<long long>(session.boxes.size()))
      throw std::runtime_error("Faust box used outside the session that made it");
    return session.boxes[i];
  }

  // ---- building boxes ---------------------------------------------------------

  inline long long wire() { require_session(); return keep(boxWire()); }
  inline long long cut() { require_session(); return keep(boxCut()); }
  inline long long int_const(long long n)
  {
    require_session();
    if(n < -2147483648LL || n > 2147483647LL) throw std::runtime_error("integer constant doesn't fit in 32 bits");
    return keep(boxInt(static_cast<int>(n)));
  }
  inline long long real_const(double x) { require_session(); return keep(boxReal(x)); }
  inline long long seq(long long a, long long b) { return keep(boxSeq(box_of(a), box_of(b))); }
  inline long long par(long long a, long long b) { return keep(boxPar(box_of(a), box_of(b))); }
  inline long long split(long long a, long long b) { return keep(boxSplit(box_of(a), box_of(b))); }
  inline long long merge(long long a, long long b) { return keep(boxMerge(box_of(a), box_of(b))); }
  inline long long rec(long long a, long long b) { return keep(boxRec(box_of(a), box_of(b))); }

  // A box from Faust source text, with the standard library available.
  inline long long import_source(std::string const &src, std::string const &lib_dir)
  {
    require_session();
    char const *av[] = { "-I", lib_dir.c_str(), nullptr };
    int in = 0, out = 0;
    std::string err;
    Box const b = DSPToBoxes(root_name, src, 2, av, &in, &out, err);
    if(!b) throw std::runtime_error(err.empty() ? "Faust import failed" : err);
    return keep(b);
  }

  // Number of inputs or outputs; throws if the box is ill-typed.
  inline int box_arity(long long h, bool outputs)
  {
    int in = 0, out = 0;
    if(!getBoxType(box_of(h), &in, &out)) throw std::runtime_error("ill-typed Faust box");
    return outputs ? out : in;
  }

  inline std::atomic<long long> compile_count{ 0 };
  inline long long compiles() { return compile_count.load(); }

  // Compiles to a new processor and returns its id.
  inline long long compile_box(long long h, bool interpreter)
  {
    ++compile_count;
    std::string const name{ root_name };
    Box const b = box_of(h);
    std::string err;
    llvm_dsp_factory *l = nullptr;
    interpreter_dsp_factory *i = nullptr;
    if(interpreter) i = createInterpreterDSPFactoryFromBoxes(name, b, 0, nullptr, err);
    else l = createDSPFactoryFromBoxes(name, b, 0, nullptr, "", err, -1);
    if(!l && !i) throw std::runtime_error(err.empty() ? "Faust compilation failed" : err);
    return add_processor(std::make_shared<processor>(std::make_shared<code>(l, i)));
  }

  // ---- offline rendering --------------------------------------------------------

  // Every input channel gets `input`. State carries on from earlier renders.
  // Read the samples with rendered_at. One thread per processor at a time.
  inline int render(long long id, int frames, double input)
  {
    if(frames < 0) throw std::runtime_error("negative frame count");
    auto const p = get_processor(id);
    int const ni = p->instance->getNumInputs(), no = p->instance->getNumOutputs(), block = 256;
    std::vector<std::vector<float>> in(ni, std::vector<float>(block, float(input)));
    std::vector<std::vector<float>> out(no, std::vector<float>(block));
    std::vector<float *> ip, op;
    for(auto &v : in) ip.push_back(v.data());
    for(auto &v : out) op.push_back(v.data());
    p->rendered_frames = frames;
    p->rendered.assign(size_t(no) * frames, 0.0f);
    for(int off = 0; off < frames; off += block)
    {
      int const n = std::min(block, frames - off);
      p->instance->compute(n, ip.data(), op.data());
      for(int c = 0; c < no; ++c)
        std::copy(out[c].begin(), out[c].begin() + n, p->rendered.begin() + size_t(c) * frames + off);
    }
    return no;
  }

  inline double rendered_at(long long id, int channel, int frame)
  {
    auto const p = get_processor(id);
    if(channel < 0 || channel >= p->instance->getNumOutputs() || frame < 0 || frame >= p->rendered_frames)
      throw std::runtime_error("sample index out of range");
    return p->rendered[size_t(channel) * p->rendered_frames + frame];
  }
}
