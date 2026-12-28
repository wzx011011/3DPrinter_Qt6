#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <optional>
#include <random>
#if defined(_MSC_VER) && defined(_M_X64) && !defined(_M_ARM64EC)
#include <intrin.h>
#endif

namespace Slic3r::StableRandom {

// std::shuffle and standard distributions do not specify the engine-to-index
// mapping. Match the forward, multiply-high permutation used by Win64 W21.
inline uint64_t multiply(uint64_t a, uint64_t b, uint64_t &high)
{
#if defined(_MSC_VER) && defined(_M_X64) && !defined(_M_ARM64EC)
    return _umul128(a, b, &high);
#elif defined(__SIZEOF_INT128__)
    const auto product = static_cast<__uint128_t>(a) * b;
    high = uint64_t(product >> 64);
    return uint64_t(product);
#else
    const uint64_t a0 = uint32_t(a), a1 = a >> 32, b0 = uint32_t(b), b1 = b >> 32;
    const uint64_t carry = a1 * b0 + ((a0 * b0) >> 32);
    high = a1 * b1 + (carry >> 32) + ((a0 * b1 + uint32_t(carry)) >> 32);
    return a * b;
#endif
}

inline uint64_t bounded(std::mt19937_64 &rng, uint64_t bound)
{
    uint64_t high;
    auto low = multiply(rng(), bound, high);
    if (low < bound) {
        const uint64_t threshold = (uint64_t(0) - bound) % bound;
        while (low < threshold)
            low = multiply(rng(), bound, high);
    }
    return high;
}

// 32-bit engine, inclusive integer range, including INT_MIN..INT_MAX.
inline int integer(std::mt19937 &rng, int lo, int hi)
{
    const uint64_t range = uint64_t(int64_t(hi) - lo) + 1;
    uint64_t product = rng() * range;
    const uint64_t threshold = (uint64_t(1) << 32) % range;
    while (uint32_t(product) < threshold)
        product = rng() * range;
    return int(int64_t(lo) + int64_t(product >> 32));
}

inline double unit(std::mt19937 &rng)
{
    const uint64_t upper = rng();
    return double((upper << 21) | (rng() >> 11)) * 0x1p-53;
}

template<class Container>
void shuffle(Container &items, std::mt19937_64 &rng)
{
    for (size_t i = 1; i < items.size(); ++i)
        std::swap(items[i], items[bounded(rng, i + 1)]);
}

// Process-wide opt-in only for effects explicitly requesting randomness.
// Parse once before reuse across workers. Zero is a valid replay seed.
inline std::optional<uint32_t> replay_seed()
{
    static const auto seed = []() -> std::optional<uint32_t> {
        const char *s = std::getenv("OWZX_SLICE_SEED");
        if (!s || !*s) return std::nullopt;
        const char *end = s + std::strlen(s);
        uint32_t result;
        auto parsed = std::from_chars(s, end, result);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
        return result;
    }();
    return seed;
}

} // namespace Slic3r::StableRandom
