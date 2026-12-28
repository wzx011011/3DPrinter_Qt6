#pragma once

#include <atomic>

namespace CrashHandlerWin::detail
{
  // DbgHelp is single-threaded. A dying thread cannot wait for another
  // thread that might already be suspended or waiting on the loader lock.
  class DbgHelpGuard final
  {
  public:
    DbgHelpGuard() noexcept : nested_(inHandler_)
    {
      if (!nested_) {
        inHandler_ = true;
        acquired_ = !busy_.test_and_set(std::memory_order_acquire);
      }
    }

    ~DbgHelpGuard()
    {
      if (acquired_)
        busy_.clear(std::memory_order_release);
      if (!nested_)
        inHandler_ = false;
    }

    DbgHelpGuard(const DbgHelpGuard &) = delete;
    DbgHelpGuard &operator=(const DbgHelpGuard &) = delete;
    bool nested() const noexcept { return nested_; }
    bool acquired() const noexcept { return acquired_; }

  private:
    inline static std::atomic_flag busy_ = ATOMIC_FLAG_INIT;
    inline static thread_local bool inHandler_ = false;
    const bool nested_;
    bool acquired_ = false;
  };
}
