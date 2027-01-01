#pragma once

#include "engine/LargeArray.hpp"

#include <type_traits>

namespace OWzx
{

// For transient work arrays only. Unspecified elements are default-initialized
// (as in new T[n]), so scalar elements MUST be assigned before reading. Use
// the vector(count, value) constructor for counters and other initialized data.
template<class T>
struct ScratchAllocator : LargeArrayAllocator<T> {
  using value_type = T;
  static_assert(std::is_trivially_copyable_v<T> && alignof(T) <= alignof(std::max_align_t));

  ScratchAllocator() noexcept = default;
  template<class U> ScratchAllocator(const ScratchAllocator<U> &) noexcept {}

  template<class U> void construct(U *p) { ::new (static_cast<void *>(p)) U; }
};

template<class T> using ScratchVector = std::vector<T, ScratchAllocator<T>>;

} // namespace OWzx
