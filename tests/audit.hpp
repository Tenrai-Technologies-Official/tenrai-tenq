// Shared audit fixture at epoch 7; TENQ_AUDIT_PROFILE selects the profile (bench by default).
#pragma once
#include "tenq.h"
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_OPENMP) && defined(_MSC_VER)
#define AUDIT_PARALLEL __pragma(omp parallel for schedule(dynamic, 16))
#elif defined(_OPENMP)
#define AUDIT_PARALLEL _Pragma("omp parallel for schedule(dynamic, 16)")
#else
#define AUDIT_PARALLEL
#endif

#ifndef TENQ_AUDIT_PROFILE
#define TENQ_AUDIT_PROFILE TENQ_PROFILE_BENCH
#endif

namespace audit {

constexpr uint32_t PROFILE = TENQ_AUDIT_PROFILE;
static_assert(PROFILE == TENQ_PROFILE_TEST || PROFILE == TENQ_PROFILE_BENCH || PROFILE == TENQ_PROFILE_PROD2G,
              "unsupported audit profile");
static_assert(PROFILE != TENQ_PROFILE_PROD2G || sizeof(size_t) >= 8,
              "the 2 GiB production audit needs a 64-bit process");
inline constexpr const char *PROFILE_NAME =
    PROFILE == TENQ_PROFILE_PROD2G ? "prod2g" : PROFILE == TENQ_PROFILE_BENCH ? "bench" : "test";
constexpr size_t PRE = TENQ_POW_PREIMAGE_BYTES;

inline int failures = 0;

inline std::string fmt(const char *f, ...) {
    char b[240];
    va_list a;
    va_start(a, f);
    std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return b;
}

inline void check(const char *name, bool ok, const std::string &detail) {
    std::printf("  [%s] %-48s %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
    if (!ok) failures++;
}

inline void info(const char *name, const std::string &detail) { std::printf("  [INFO] %-48s %s\n", name, detail.c_str()); }

inline int result(const char *title) {
    std::printf("\n%s %s (%d failed)\n", title, failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}

inline void fixture(uint8_t p[PRE]) {
    std::memset(p, 0, PRE);
    std::memcpy(p, "TRAI_POW_V1", 11);
    for (unsigned i = 0; i < 48; i++) p[TENQ_OFF_CHAIN + i] = (uint8_t)(i * 3u + 1u);
    p[60] = 1;
    p[TENQ_OFF_ALGO] = (uint8_t)TENQ_ALGORITHM_ID;
    for (unsigned i = 0; i < 48; i++) p[TENQ_OFF_WORKREF + i] = (uint8_t)(0xa5u ^ i);
    for (unsigned i = 110; i < TENQ_OFF_NONCE; i++) p[i] = (uint8_t)(i * 17u + 23u);
    for (unsigned i = 0; i < 32; i++) p[TENQ_OFF_NONCE + i] = (uint8_t)i;
    for (unsigned i = 0; i < 32; i++) p[TENQ_OFF_EXTRANONCE + i] = (uint8_t)(i * 5u);
}

inline void set_nonce(uint8_t p[PRE], uint64_t c) {
    for (int j = 0; j < 8; j++) p[TENQ_OFF_NONCE + j] = (uint8_t)(c >> (8 * j));
}

inline unsigned popcount(uint32_t x) {
    unsigned n = 0;
    for (; x; x &= x - 1) n++;
    return n;
}

inline unsigned hamming(const uint8_t a[32], const uint8_t b[32]) {
    unsigned h = 0;
    for (int i = 0; i < 32; i++) h += popcount((uint8_t)(a[i] ^ b[i]));
    return h;
}

inline int bit(const uint8_t v[32], unsigned i) { return (v[i >> 3] >> (7 - (i & 7))) & 1; }

inline unsigned leading_zeros(const uint8_t v[32]) {
    for (unsigned i = 0; i < 32; i++)
        if (v[i]) {
            unsigned n = 8 * i;
            for (uint8_t x = v[i]; !(x & 0x80); x <<= 1) n++;
            return n;
        }
    return 256;
}

struct Rng {
    uint64_t s;
    uint64_t next() {
        s += 0x9e3779b97f4a7c15ull;
        uint64_t x = s;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        return x ^ (x >> 31);
    }
    uint32_t below(uint32_t n) { return (uint32_t)(next() % n); }
};

struct Epoch {
    tenq_profile p{};
    uint8_t seed[64];
    std::vector<uint32_t> cache, data;
    explicit Epoch(uint32_t epoch = 7) {
        uint8_t pre[PRE];
        fixture(pre);
        tenq_profile_get(PROFILE, &p);
        cache.resize((size_t)tenq_cache_words(PROFILE));
        data.resize((size_t)tenq_dataset_words(PROFILE));
        if (!tenq_epoch_seed(PROFILE, pre + TENQ_OFF_CHAIN, epoch, seed) ||
            !tenq_cache_make(PROFILE, pre + TENQ_OFF_CHAIN, epoch, cache.data(), cache.size()) ||
            !tenq_dataset_make(PROFILE, cache.data(), cache.size(), seed, data.data(), data.size())) {
            std::printf("epoch setup failed\n");
            std::exit(2);
        }
    }
    uint32_t items() const { return (uint32_t)(data.size() / TENQ_ITEM_WORDS); }
    void value(const uint8_t pre[PRE], uint8_t out[32]) const {
        if (!tenq_evaluate(PROFILE, pre, seed, data.data(), data.size(), out)) {
            std::printf("evaluation failed\n");
            std::exit(2);
        }
    }
    void value_at(uint64_t nonce, uint8_t out[32]) const {
        uint8_t pre[PRE];
        fixture(pre);
        set_nonce(pre, nonce);
        value(pre, out);
    }
};

} // namespace audit
