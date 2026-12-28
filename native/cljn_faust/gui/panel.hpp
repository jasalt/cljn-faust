// Controls for a list of parameters, drawn with Dear ImGui. The REPL window and
// exported plugins share them.
#pragma once

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace cfaust_gui
{
  struct control
  {
    std::string path; // groups and label joined with "/"
    double value, init, lo, hi, step;

    bool toggle() const { return lo == 0 && hi == 1 && step == 1; }
    bool number() const { return hi - lo >= 1000000; } // no useful range for a knob
    // Wide positive ranges, such as frequencies.
    bool log() const { return lo > 0 && hi / lo >= 50; }
    std::string label() const
    {
      auto const slash = path.rfind('/');
      return slash == std::string::npos ? path : path.substr(slash + 1);
    }
    std::string group() const
    {
      auto const slash = path.rfind('/');
      return slash == std::string::npos ? "" : path.substr(0, slash);
    }
    // Knob positions go from 0 to 1.
    double position(double v) const
    {
      if(hi <= lo) return 0;
      return std::clamp(log() ? std::log(v / lo) / std::log(hi / lo) : (v - lo) / (hi - lo), 0.0, 1.0);
    }
    double value_at(double p) const
    {
      if(p <= 0) return lo;
      if(p >= 1) return hi;
      double const v = log() ? lo * std::exp(p * std::log(hi / lo)) : lo + p * (hi - lo);
      return step > 0 ? std::clamp(lo + std::round((v - lo) / step) * step, lo, hi) : v;
    }
    std::string text() const
    {
      char s[32];
      int const whole = int(std::floor(std::log10(std::max(1.0, std::fabs(value)))));
      int const wanted = step > 0 ? std::max(0, int(std::ceil(-std::log10(step) - 1.0e-4))) : 3;
      std::snprintf(s, sizeof s, "%.*f", std::clamp(3 - whole, 0, wanted), value);
      return s;
    }
  };

  // A change of one control. Values come between a begin and an end.
  enum class edit { begin, value, end };
  using report_fn = std::function<void(control const &, edit, double)>;

  // Middles of the controls in the last frame, by path. For tests.
  using places = std::map<std::string, ImVec2>;

  constexpr float cell_width = 84, cell_height = 92, knob_radius = 21;

  inline void centred(ImDrawList &d, float middle, float y, ImU32 ink, std::string const &s)
  {
    float const w = ImGui::CalcTextSize(s.c_str()).x;
    d.AddText(ImVec2(std::floor(middle - std::min(w, cell_width - 4) / 2), y), ink, s.c_str());
  }

  // Drag up or down (Shift: fine), or use the wheel; double-click for the start
  // value. Clicks flip a switch.
  inline void draw_control(control const &c, report_fn const &report, places *found)
  {
    ImGui::PushID(c.path.c_str());
    ImVec2 const at = ImGui::GetCursorScreenPos();
    ImVec2 const mid(at.x + cell_width / 2, at.y + knob_radius + 2);
    if(found) (*found)[c.path] = mid;
    ImDrawList &d = *ImGui::GetWindowDrawList();
    float const line = ImGui::GetTextLineHeight();
    ImGui::PushClipRect(at, ImVec2(at.x + cell_width, at.y + cell_height), true);
    bool lit = false;
    if(c.number())
    {
      double v = c.value;
      ImGui::SetCursorScreenPos(ImVec2(at.x + 4, mid.y - ImGui::GetFrameHeight() / 2));
      ImGui::SetNextItemWidth(cell_width - 8);
      ImGui::InputDouble("##number", &v, 0, 0, "%.6g");
      if(ImGui::IsItemDeactivatedAfterEdit() && std::isfinite(v))
      {
        report(c, edit::begin, 0);
        report(c, edit::value, std::clamp(v, c.lo, c.hi));
        report(c, edit::end, 0);
      }
      lit = ImGui::IsItemHovered() || ImGui::IsItemActive();
    }
    else
    {
      ImGui::InvisibleButton("control", ImVec2(cell_width, cell_height - line));
      bool const on = c.value >= 0.5, active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
      lit = active || hovered;
      ImU32 const ink = ImGui::GetColorU32(ImVec4(0.38f, 0.82f, 0.63f, lit ? 1.0f : 0.85f)), rail = IM_COL32(48, 64, 76, 255);
      if(ImGui::IsItemActivated()) report(c, edit::begin, 0);
      if(c.toggle())
      {
        if(ImGui::IsItemActivated()) report(c, edit::value, on ? 0 : 1);
        ImVec2 const a(mid.x - 18, mid.y - 9), b(mid.x + 18, mid.y + 9);
        d.AddRectFilled(a, b, on ? ink : rail, 9);
        d.AddCircleFilled(ImVec2(on ? b.x - 9 : a.x + 9, mid.y), 7, IM_COL32(235, 240, 240, 255));
      }
      else
      {
        // The position is kept while dragging, so that rounding to steps and
        // changes from elsewhere don't disturb it.
        ImGuiID const held = ImGui::GetID("position");
        ImGuiStorage &store = *ImGui::GetStateStorage();
        double const now = c.position(c.value);
        ImGuiIO const &io = ImGui::GetIO();
        if(ImGui::IsItemActivated()) store.SetFloat(held, float(now));
        if(hovered && ImGui::IsMouseDoubleClicked(0))
        {
          store.SetFloat(held, float(c.position(c.init)));
          report(c, edit::value, c.init);
        }
        else if(active && io.MouseDelta.y != 0)
        {
          float const p = std::clamp(store.GetFloat(held) - io.MouseDelta.y / (io.KeyShift ? 1500.0f : 150.0f), 0.0f, 1.0f);
          store.SetFloat(held, p);
          if(double const v = c.value_at(p); v != c.value) report(c, edit::value, v);
        }
        if(hovered && !active)
        {
          ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY); // or the window scrolls
          if(io.MouseWheel != 0)
          {
            double const by = std::max(io.KeyShift ? 0.002 : 0.02, c.log() || c.hi <= c.lo ? 0 : c.step / (c.hi - c.lo));
            report(c, edit::begin, 0);
            report(c, edit::value, c.value_at(now + by * io.MouseWheel));
            report(c, edit::end, 0);
          }
        }
        float const from = 2.356f, sweep = 4.712f, a = from + sweep * float(now);
        d.PathArcTo(mid, knob_radius - 2, from, from + sweep);
        d.PathStroke(rail, 4);
        if(now > 0)
        {
          d.PathArcTo(mid, knob_radius - 2, from, a);
          d.PathStroke(ink, 4);
        }
        d.AddLine(mid, ImVec2(mid.x + std::cos(a) * (knob_radius - 7), mid.y + std::sin(a) * (knob_radius - 7)), ink, 2);
      }
      if(ImGui::IsItemDeactivated()) report(c, edit::end, 0);
    }
    ImU32 const text = ImGui::GetColorU32(ImGuiCol_Text, lit ? 1.0f : 0.8f);
    centred(d, mid.x, at.y + 2 * knob_radius + 6, text, c.label());
    if(!c.number() && !c.toggle()) centred(d, mid.x, at.y + 2 * knob_radius + 6 + line, ImGui::GetColorU32(ImGuiCol_TextDisabled), c.text());
    ImGui::PopClipRect();
    ImGui::PopID();
  }

  // The controls in rows, with a heading for each Faust group.
  inline void draw_controls(std::vector<control> const &all, report_fn const &report, places *found = nullptr)
  {
    int const columns = std::max(1, int(ImGui::GetContentRegionAvail().x / cell_width));
    int column = 0;
    ImVec2 row = ImGui::GetCursorScreenPos();
    std::string group;
    auto next_row = [&] {
      if(column) row.y += cell_height;
      column = 0;
      ImGui::SetCursorScreenPos(row);
    };
    for(control const &c : all)
    {
      if(c.group() != group)
      {
        next_row();
        group = c.group();
        ImGui::TextDisabled("%s", group.c_str());
        row = ImGui::GetCursorScreenPos();
      }
      if(column == columns) next_row();
      ImGui::SetCursorScreenPos(ImVec2(row.x + float(column++) * cell_width, row.y));
      draw_control(c, report, found);
    }
    next_row();
    ImGui::Dummy(ImVec2(1, 1)); // tells ImGui where the content ends
  }

  // Fills the window. Call end_page() after the content.
  inline void begin_page()
  {
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("page", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground
                                    | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
  }
  inline void end_page() { ImGui::End(); }
}
