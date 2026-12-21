#pragma once

#include <cstdint>
#include <utility>

namespace shabbat {

// ---------------------------------------------------------------------------
// Exact 32-bit JavaScript-Compatible mulberry32 PRNG (1:1 TS/Python parity)
// ---------------------------------------------------------------------------
struct Mulberry32 {
    uint32_t a;

    explicit constexpr Mulberry32(uint32_t seed) noexcept : a(seed) {}

    constexpr uint32_t next_u32() noexcept {
        a = a + 0x6D2B79F5u;
        uint32_t t = (a ^ (a >> 15)) * (1u | a);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return t ^ (t >> 14);
    }

    // Exact bit-for-bit match of JS Math.floor(rng() * bound) for bound <= 2^21.
    // Proof: out < 2^32 and bound <= 28 => out * bound < 2^37 < 2^53 (exact IEEE-754 double).
    constexpr uint32_t next_below(uint32_t bound) noexcept {
        uint32_t out = next_u32();
        return static_cast<uint32_t>((static_cast<uint64_t>(out) * static_cast<uint64_t>(bound)) >> 32);
    }
};

// Exact Fisher-Yates shuffle matching src/engine/helpers.ts shuffleWithRng
template <typename T>
inline void shuffle_with_mulberry(T* arr, int n, Mulberry32& rng) noexcept {
    for (int i = n - 1; i > 0; --i) {
        int j = static_cast<int>(rng.next_below(static_cast<uint32_t>(i + 1)));
        std::swap(arr[i], arr[j]);
    }
}

// Exact Event Discard reshuffle PRNG from src/engine/events.ts:101
constexpr Mulberry32 make_reshuffle_rng(uint32_t seed, uint16_t total_turns, uint8_t round_num) noexcept {
    uint32_t s = seed + static_cast<uint32_t>(total_turns) * 7919u + static_cast<uint32_t>(round_num) * 131u;
    return Mulberry32(s);
}

// ---------------------------------------------------------------------------
// Fast Non-Game Search PRNG (SplitMix64 + Xoshiro256** for MCTS / Self-Play)
// NEVER used for real game setup/reshuffle; strictly for solver randomness.
// ---------------------------------------------------------------------------
struct FastRng {
    uint64_t s[4];

    static constexpr uint64_t splitmix64(uint64_t& x) noexcept {
        uint64_t z = (x += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    explicit constexpr FastRng(uint64_t seed = 0x123456789ABCDEF0ULL) noexcept {
        uint64_t x = seed ? seed : 0x9E3779B97F4A7C15ULL;
        s[0] = splitmix64(x);
        s[1] = splitmix64(x);
        s[2] = splitmix64(x);
        s[3] = splitmix64(x);
    }

    static constexpr uint64_t rotl(uint64_t x, int k) noexcept {
        return (x << k) | (x >> (64 - k));
    }

    constexpr uint64_t next_u64() noexcept {
        const uint64_t result = rotl(s[1] * 5ULL, 7) * 9ULL;
        const uint64_t t = s[1] << 17;
        s[2] ^= s[0];
        s[3] ^= s[1];
        s[1] ^= s[2];
        s[0] ^= s[3];
        s[2] ^= t;
        s[3] = rotl(s[3], 45);
        return result;
    }

    constexpr uint32_t next_u32() noexcept {
        return static_cast<uint32_t>(next_u64() >> 32);
    }

    constexpr uint32_t next_below(uint32_t bound) noexcept {
        return static_cast<uint32_t>((static_cast<uint64_t>(next_u32()) * static_cast<uint64_t>(bound)) >> 32);
    }

    // Uniform double in [0, 1)
    constexpr double next_double() noexcept {
        return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
    }

    constexpr float next_float() noexcept {
        return static_cast<float>(next_u32() >> 8) * (1.0f / 16777216.0f);
    }

    template <typename T>
    void shuffle(T* arr, int n) noexcept {
        for (int i = n - 1; i > 0; --i) {
            int j = static_cast<int>(next_below(static_cast<uint32_t>(i + 1)));
            std::swap(arr[i], arr[j]);
        }
    }
};

}  // namespace shabbat
