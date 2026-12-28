// A window with its own OpenGL and Dear ImGui context: top-level, or embedded in
// a plugin host's window. All calls to one window belong to one thread. Needs
// Pugl and Dear ImGui. X11 only. Adapted from ../planet-synth.
#pragma once

#ifndef PUGL_STATIC
  #define PUGL_STATIC
#endif
#include <backends/imgui_impl_opengl3.h>
#include <imgui.h>
#include <pugl/gl.h>
#include <pugl/pugl.h>

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace cfaust_gui
{
  struct window
  {
    static constexpr int min_width = 240, min_height = 160;

    std::function<void()> draw; // makes one frame with ImGui calls; if it throws, the frame is cut short
    int width{ 0 }, height{ 0 };
    long frames{ 0 };
    bool closing{ false }; // the user asked for it
    bool capture{ false }; // copy the next frame to `captured`: RGB, bottom row first
    std::vector<std::uint8_t> captured;
    std::string error;

    window() = default;
    window(window const &) = delete;
    window &operator=(window const &) = delete;
    ~window() { close(); }

    // parent: the X11 window to embed in, or 0 for a top-level one.
    [[nodiscard]] bool open(char const *title, int w, int h, std::uintptr_t parent = 0)
    {
      if(view) return true;
      closing = false;
      world = puglNewWorld(parent ? PUGL_MODULE : PUGL_PROGRAM, 0);
      if(!world)
      {
        error = "can't connect to the X11 display";
        return false;
      }
      puglSetWorldString(world, PUGL_CLASS_NAME, "cljn-faust");
      view = puglNewView(world);
      if(!view)
      {
        error = "no memory for a window";
        close();
        return false;
      }
      puglSetHandle(view, this);
      puglSetBackend(view, puglGlBackend());
      puglSetEventFunc(view, [](PuglView *v, PuglEvent const *e) {
        // Pugl is C, so nothing may be thrown through it.
        try { static_cast<window *>(puglGetHandle(v))->handle(*e); }
        catch(...) { return PUGL_UNKNOWN_ERROR; }
        return PUGL_SUCCESS;
      });
      puglSetViewString(view, PUGL_WINDOW_TITLE, title);
      puglSetSizeHint(view, PUGL_DEFAULT_SIZE, PuglSpan(w), PuglSpan(h));
      puglSetSizeHint(view, PUGL_MIN_SIZE, min_width, min_height);
      puglSetViewHint(view, PUGL_RESIZABLE, 1);
      puglSetViewHint(view, PUGL_CONTEXT_VERSION_MAJOR, 3);
      puglSetViewHint(view, PUGL_CONTEXT_VERSION_MINOR, 3);
      puglSetViewHint(view, PUGL_CONTEXT_PROFILE, PUGL_OPENGL_CORE_PROFILE);
      puglSetViewHint(view, PUGL_DOUBLE_BUFFER, 1);
      // Waiting for vsync would block a host's main thread; the caller paces frames.
      puglSetViewHint(view, PUGL_SWAP_INTERVAL, 0);
      if(parent)
      {
        puglSetParentWindow(view, parent);
        // Otherwise Pugl adds the parent's own position to the view's.
        puglSetPosition(view, 0, 0);
      }
      width = w;
      height = h;
      if(PuglStatus const s = puglRealize(view); s != PUGL_SUCCESS || !gui)
      {
        error = s != PUGL_SUCCESS ? puglStrerror(s) : "needs OpenGL 3.3";
        close();
        return false;
      }
      error.clear();
      return true;
    }
    void show()
    {
      if(view) puglShow(view, puglGetParentWindow(view) ? PUGL_SHOW_PASSIVE : PUGL_SHOW_RAISE);
    }
    void hide() { if(view) puglHide(view); }
    void resize(int w, int h) { if(view) puglSetSize(view, unsigned(w), unsigned(h)); }
    void close()
    {
      if(view) puglFreeView(view); // sends PUGL_UNREALIZE
      if(world) puglFreeWorld(world);
      view = nullptr;
      world = nullptr;
    }
    // Handles events for up to `timeout` seconds, then draws if visible.
    void update(double timeout) { if(world) puglUpdate(world, timeout); }
    bool is_open() const { return view; }
    std::uintptr_t native() const { return view ? puglGetNativeView(view) : 0; }

  private:
    // ImGui's loader checks this only the first time, and later calls functions
    // it didn't find.
    static bool has_opengl_3_3()
    {
      auto const *const text = reinterpret_cast<char const *>(glGetString(GL_VERSION));
      return text && (text[0] > '3' || (text[0] == '3' && text[1] == '.' && text[2] >= '3'));
    }

    static ImGuiKey key_of(std::uint32_t k)
    {
      switch(k)
      {
        case PUGL_KEY_BACKSPACE: return ImGuiKey_Backspace;
        case PUGL_KEY_DELETE: return ImGuiKey_Delete;
        case PUGL_KEY_ENTER: return ImGuiKey_Enter;
        case PUGL_KEY_PAD_ENTER: return ImGuiKey_KeypadEnter;
        case PUGL_KEY_ESCAPE: return ImGuiKey_Escape;
        case PUGL_KEY_TAB: return ImGuiKey_Tab;
        case PUGL_KEY_LEFT: return ImGuiKey_LeftArrow;
        case PUGL_KEY_RIGHT: return ImGuiKey_RightArrow;
        case PUGL_KEY_HOME: return ImGuiKey_Home;
        case PUGL_KEY_END: return ImGuiKey_End;
        case 'a': return ImGuiKey_A;
        default: return ImGuiKey_None;
      }
    }

    void handle(PuglEvent const &e)
    {
      if(e.type == PUGL_REALIZE)
      {
        if(!has_opengl_3_3()) return; // open() then fails
        gui = ImGui::CreateContext();
        ImGui::SetCurrentContext(gui);
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().LogFilename = nullptr;
        // A frame that was cut short is closed by ImGui, without an assert.
        ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
        ImGui::GetIO().ConfigErrorRecoveryEnableTooltip = false;
        if(!ImGui_ImplOpenGL3_Init())
        {
          ImGui::DestroyContext(gui);
          gui = nullptr;
        }
        return;
      }
      if(!gui) return;
      // Several windows can share this thread, each with its own context.
      ImGui::SetCurrentContext(gui);
      ImGuiIO &io = ImGui::GetIO();
      auto mods = [&](PuglMods m) {
        io.AddKeyEvent(ImGuiMod_Shift, m & PUGL_MOD_SHIFT);
        io.AddKeyEvent(ImGuiMod_Ctrl, m & PUGL_MOD_CTRL);
      };
      switch(e.type)
      {
        case PUGL_UNREALIZE:
          ImGui_ImplOpenGL3_Shutdown();
          ImGui::DestroyContext(gui);
          gui = nullptr;
          break;
        case PUGL_CONFIGURE:
          width = e.configure.width;
          height = e.configure.height;
          break;
        case PUGL_UPDATE: puglPostRedisplay(view); break;
        case PUGL_EXPOSE: frame(); break;
        case PUGL_CLOSE: closing = true; break;
        case PUGL_FOCUS_IN: io.AddFocusEvent(true); break;
        case PUGL_FOCUS_OUT: io.AddFocusEvent(false); break;
        case PUGL_MOTION:
          io.AddMousePosEvent(float(e.motion.x), float(e.motion.y));
          mods(e.motion.state);
          break;
        case PUGL_POINTER_OUT:
          // A drag keeps going outside the window.
          if(!io.MouseDown[0]) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
          break;
        case PUGL_BUTTON_PRESS:
        case PUGL_BUTTON_RELEASE:
          // An embedded window gets no keys until it asks for them.
          if(e.type == PUGL_BUTTON_PRESS && !puglHasFocus(view)) puglGrabFocus(view);
          mods(e.button.state);
          io.AddMousePosEvent(float(e.button.x), float(e.button.y));
          // Pugl and ImGui both number buttons left, right, middle.
          if(e.button.button < 3) io.AddMouseButtonEvent(int(e.button.button), e.type == PUGL_BUTTON_PRESS);
          break;
        case PUGL_SCROLL:
          mods(e.scroll.state);
          io.AddMousePosEvent(float(e.scroll.x), float(e.scroll.y));
          io.AddMouseWheelEvent(float(e.scroll.dx), float(e.scroll.dy));
          break;
        case PUGL_KEY_PRESS:
        case PUGL_KEY_RELEASE:
          mods(e.key.state);
          if(ImGuiKey const k = key_of(e.key.key); k != ImGuiKey_None) io.AddKeyEvent(k, e.type == PUGL_KEY_PRESS);
          break;
        case PUGL_TEXT:
          if(e.text.character >= 32 && e.text.character != 127) io.AddInputCharacter(e.text.character);
          break;
        default: break;
      }
    }

    void frame()
    {
      ImGuiIO &io = ImGui::GetIO();
      double const now = puglGetTime(world);
      io.DisplaySize = ImVec2(float(width), float(height));
      io.DeltaTime = float(std::clamp(now - last, 0.0001, 0.25));
      last = now;
      ImGui_ImplOpenGL3_NewFrame();
      ImGui::NewFrame();
      try { if(draw) draw(); }
      catch(...) {} // the next frame tries again
      ImGui::Render();
      glViewport(0, 0, width, height);
      glClearColor(0.06f, 0.08f, 0.09f, 1);
      glClear(GL_COLOR_BUFFER_BIT);
      ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
      if(capture)
      {
        capture = false;
        captured.clear(); // stays empty if there is no memory
        captured.resize(std::size_t(width) * std::size_t(height) * 3);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, captured.data());
      }
      ++frames;
    }

    PuglWorld *world{ nullptr };
    PuglView *view{ nullptr };
    ImGuiContext *gui{ nullptr };
    double last{ 0 };
  };
}
