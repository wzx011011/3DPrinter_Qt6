// The engine includes the CMake-generated copy, while core also builds
// without the engine. Both paths must see a single allocator definition.
#ifndef OWZX_LARGE_ARRAY_HPP
#define OWZX_LARGE_ARRAY_HPP

#include <cstddef>
#include <limits>
#include <memory>
#include <new>
#include <vector>
#ifdef __APPLE__
#include <sys/mman.h>
#endif

namespace OWzx
{

// Darwin can keep freed large malloc blocks resident across plate jobs.
// Map only large, contiguous buffers. The vector owns the mapping until
// its storage is actually released, including after a cross-thread move.
template<class T>
struct LargeArrayAllocator {
  using value_type = T;

  LargeArrayAllocator() noexcept = default;
  template<class U> LargeArrayAllocator(const LargeArrayAllocator<U> &) noexcept {}

  T *allocate(std::size_t n)
  {
    if (n > std::numeric_limits<std::size_t>::max() / sizeof(T))
      throw std::bad_array_new_length();
#ifdef __APPLE__
    static_assert(alignof(T) <= alignof(std::max_align_t));
    if (n * sizeof(T) >= mappingThreshold) {
      void *p = mmap(nullptr, n * sizeof(T), PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
      if (p == MAP_FAILED)
        throw std::bad_alloc();
      return static_cast<T *>(p);
    }
#endif
    return std::allocator<T>{}.allocate(n);
  }

  void deallocate(T *p, std::size_t n) noexcept
  {
#ifdef __APPLE__
    if (n * sizeof(T) >= mappingThreshold) {
      munmap(p, n * sizeof(T));
      return;
    }
#endif
    std::allocator<T>{}.deallocate(p, n);
  }

  template<class U> bool operator==(const LargeArrayAllocator<U> &) const noexcept { return true; }
  template<class U> bool operator!=(const LargeArrayAllocator<U> &) const noexcept { return false; }

private:
  static constexpr std::size_t mappingThreshold = 4 * 1024 * 1024;
};

// Preserve normal element initialization for published arrays. Platforms
// without a mapping policy also retain the exact std::vector<T> type.
#ifdef __APPLE__
template<class T> using LargeVector = std::vector<T, LargeArrayAllocator<T>>;
#else
template<class T> using LargeVector = std::vector<T>;
#endif

} // namespace OWzx

#endif
