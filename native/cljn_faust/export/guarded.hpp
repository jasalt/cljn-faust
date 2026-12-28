// Keeps exceptions inside a plugin. Hosts are C: an exception that reached one
// would end it. Every callback that can throw goes through here, also those that
// only allocate.
#pragma once

namespace cfaust
{
  template <class T, class F>
  T guarded(T otherwise, F const &f) noexcept
  {
    try { return f(); }
    catch(...) { return otherwise; }
  }
  template <class F>
  void guarded(F const &f) noexcept
  {
    try { f(); }
    catch(...) {}
  }
}
