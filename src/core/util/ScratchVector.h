#pragma once

#include <cstddef>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <vector>
#ifdef __APPLE__
#include <sys/mman.h>
#endif

namespace OWzx
{

// For transient work arrays only. Unspecified elements are default-initialized
// (as in new T[n]), so scalar elements MUST be assigned before reading. Use
// the vector(count, value) constructor for counters and other initialized data.
template<class T>
struct ScratchAllocator {
  using value_type = T;
  static_assert(std::is_trivially_copyable_v<T> && alignof(T) <= alignof(std::max_align_t));

  ScratchAllocator() noexcept = default;
  template<class U> ScratchAllocator(const ScratchAllocator<U> &) noexcept {}

  T *allocate(std::size_t n)
  {
    if (n > std::numeric_limits<std::size_t>::max() / sizeof(T))
      throw std::bad_array_new_length();
#ifdef __APPLE__
    // Darwin can keep hundreds of MiB of freed large blocks resident in
    // malloc zones. Give large, short-lived arrays their own VM lifetime.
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

  template<class U> void construct(U *p) { ::new (static_cast<void *>(p)) U; }
  template<class U> bool operator==(const ScratchAllocator<U> &) const noexcept { return true; }
  template<class U> bool operator!=(const ScratchAllocator<U> &) const noexcept { return false; }

private:
  static constexpr std::size_t mappingThreshold = 4 * 1024 * 1024;
};

template<class T> using ScratchVector = std::vector<T, ScratchAllocator<T>>;

} // namespace OWzx
