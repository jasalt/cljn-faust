// For dense_loops.jank.
#pragma once

#include <cljn_faust/engine.hpp>
#include <cljn_faust/timer.hpp>
namespace cfaust_test
{
  // Renders `minutes` in pieces and compares each rise from silence with
  // k * frames_per_beat, counted from beat 0. Needs a clock that starts at 0.
  struct drift { long long notes; double worst; double last; };
  inline drift measure_drift(int minutes, double frames_per_beat)
  {
    drift d{ 0, 0, 0 };
    long long at = 0;
    float before = 0;
    for(int piece = 0; piece < minutes * 6; ++piece)
    {
      cfaust::capture(480000, 256);
      for(size_t i = 0; i < cfaust::eng.captured.size(); i += 2, ++at)
      {
        float const v = cfaust::eng.captured[i];
        if(v > 0 && before <= 0)
        {
          double const late = double(at) - double(d.notes) * frames_per_beat;
          if(std::fabs(late) > std::fabs(d.worst)) d.worst = late;
          d.last = late;
          ++d.notes;
        }
        before = v;
      }
    }
    return d;
  }
  inline double drift_notes(drift const &d) { return double(d.notes); }
  inline double drift_worst(drift const &d) { return d.worst; }
  inline double drift_last(drift const &d) { return d.last; }
}
