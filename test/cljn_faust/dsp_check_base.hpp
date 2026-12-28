// A base class for the third header of dsp_check.cpp.
#pragma once
#include "cljn_faust_dsp.hpp"

namespace host
{
  struct base : dsp
  {
    float twice(float x) const { return 2 * x; }
  };
}
