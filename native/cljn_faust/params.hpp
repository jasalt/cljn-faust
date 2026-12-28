// Live parameters of one instance: Faust sliders, number entries, buttons and
// checkboxes.
//
// Control threads write `value`; the audio thread copies it into Faust's zone
// before each block. Nothing else writes the zones while audio runs.
#pragma once

#include <faust/gui/UI.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace cfaust
{
  // Name given to compiled processors and imports. Faust uses one or the other
  // as the root UI group, so they must be the same.
  constexpr char const *root_name = "cljn_faust";

  struct param
  {
    std::string label, path; // path: groups and label joined with "/"
    float init, lo, hi, step;
    float *zone;
    std::atomic<float> value;
    bool touched{ false }; // set by the user, so carried across swaps

    float set(float v)
    {
      v = std::clamp(v, lo, hi);
      value.store(v, std::memory_order_relaxed);
      touched = true;
      return v;
    }
  };

  struct param_collector : UI
  {
    std::vector<std::unique_ptr<param>> params;
    std::vector<std::string> groups;

    void add(char const *label, float *zone, float init, float lo, float hi, float step)
    {
      std::string path;
      for(size_t i = 0; i < groups.size(); ++i)
        if(i > 0 || groups[i] != root_name) path += groups[i] + "/";
      params.push_back(std::unique_ptr<param>{ new param{ label, path + label, init, lo, hi, step, zone, { init } } });
    }

    void openTabBox(char const *l) override { groups.push_back(l); }
    void openHorizontalBox(char const *l) override { groups.push_back(l); }
    void openVerticalBox(char const *l) override { groups.push_back(l); }
    void closeBox() override { groups.pop_back(); }
    void addButton(char const *l, float *z) override { add(l, z, 0, 0, 1, 1); }
    void addCheckButton(char const *l, float *z) override { add(l, z, 0, 0, 1, 1); }
    void addVerticalSlider(char const *l, float *z, float i, float a, float b, float s) override { add(l, z, i, a, b, s); }
    void addHorizontalSlider(char const *l, float *z, float i, float a, float b, float s) override { add(l, z, i, a, b, s); }
    void addNumEntry(char const *l, float *z, float i, float a, float b, float s) override { add(l, z, i, a, b, s); }
    void addHorizontalBargraph(char const *, float *, float, float) override {}
    void addVerticalBargraph(char const *, float *, float, float) override {}
    void addSoundfile(char const *, char const *, Soundfile **) override {}
    void declare(float *, char const *, char const *) override {}
  };
}
