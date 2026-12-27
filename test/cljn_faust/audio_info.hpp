// What the running audio driver got, for the listening test.
#pragma once
#include <cljn_faust/engine.hpp>
#include <cstring>
#include <pthread.h>
#include <sched.h>
#include <sstream>

namespace audio_info
{
  // Call while audio runs.
  inline std::string describe()
  {
    std::ostringstream o;
    std::lock_guard<std::mutex> const l{ cfaust::eng.control };
    if(cfaust::eng.driver == cfaust::driver_kind::portaudio)
    {
      auto const *d = Pa_GetDeviceInfo(Pa_GetDefaultOutputDevice());
      auto const *a = d ? Pa_GetHostApiInfo(d->hostApi) : nullptr;
      auto const *s = Pa_GetStreamInfo(cfaust::eng.stream);
      o << "device " << (d ? d->name : "?") << ", " << (a ? a->name : "?");
      if(s) o << ", " << s->sampleRate << " Hz, latency " << s->outputLatency * 1000 << " ms";
    }
    else o << "null driver";
    // libstdc++'s thread id holds just the pthread_t.
    std::thread::id const id = cfaust::audio_thread.load();
    static_assert(sizeof(id) == sizeof(pthread_t));
    if(id == std::thread::id{}) { o << "; audio thread not seen yet"; return o.str(); }
    pthread_t t;
    std::memcpy(&t, &id, sizeof t);
    int policy = 0;
    sched_param param{};
    if(pthread_getschedparam(t, &policy, &param)) o << "; audio thread policy unknown";
    else
    {
      policy &= ~0x40000000; // SCHED_RESET_ON_FORK
      o << "; audio thread " << (policy == SCHED_FIFO ? "SCHED_FIFO" : policy == SCHED_RR ? "SCHED_RR"
                               : policy == SCHED_OTHER ? "SCHED_OTHER (not real-time)" : "other policy")
        << " priority " << param.sched_priority;
    }
    return o.str();
  }
}
