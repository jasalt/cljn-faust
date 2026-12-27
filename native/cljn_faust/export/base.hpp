// The parts of Faust's headers that generated code and instrument.hpp need.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#define FAUSTFLOAT float

struct Meta
{
  virtual ~Meta() = default;
  virtual void declare(char const *key, char const *value) = 0;
};

struct Soundfile;

struct UI
{
  virtual ~UI() = default;
  virtual void openTabBox(char const *label) = 0;
  virtual void openHorizontalBox(char const *label) = 0;
  virtual void openVerticalBox(char const *label) = 0;
  virtual void closeBox() = 0;
  virtual void addButton(char const *label, float *zone) = 0;
  virtual void addCheckButton(char const *label, float *zone) = 0;
  virtual void addVerticalSlider(char const *label, float *zone, float init, float lo, float hi, float step) = 0;
  virtual void addHorizontalSlider(char const *label, float *zone, float init, float lo, float hi, float step) = 0;
  virtual void addNumEntry(char const *label, float *zone, float init, float lo, float hi, float step) = 0;
  virtual void addSoundfile(char const *label, char const *file, Soundfile **zone) = 0;
  virtual void addHorizontalBargraph(char const *, float *, float, float) = 0;
  virtual void addVerticalBargraph(char const *, float *, float, float) = 0;
  virtual void declare(float *, char const *, char const *) = 0;
};

struct dsp
{
  virtual ~dsp() = default;
  virtual int getNumInputs() = 0;
  virtual int getNumOutputs() = 0;
  virtual void buildUserInterface(UI *ui) = 0;
  virtual void init(int sample_rate) = 0;
  virtual void instanceClear() = 0;
  virtual void compute(int count, float **inputs, float **outputs) = 0;
};
