#pragma once
#include "tenq.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace tool {

inline double seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

inline std::string hex(const uint8_t *p, size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; i++) {
        s += digits[p[i] >> 4];
        s += digits[p[i] & 15];
    }
    return s;
}

inline uint32_t profile_of(const std::string &name) {
    if (name == "test") return TENQ_PROFILE_TEST;
    if (name == "bench") return TENQ_PROFILE_BENCH;
    if (name == "prod2g") return TENQ_PROFILE_PROD2G;
    throw std::runtime_error("unknown profile " + name + "; test, bench or prod2g");
}

// The fixture of vectors/tenq_vectors.json.
inline void fixture(uint8_t pre[TENQ_POW_PREIMAGE_BYTES]) {
    std::memset(pre, 0, TENQ_POW_PREIMAGE_BYTES);
    std::memcpy(pre, "TRAI_POW_V1", 11);
    for (unsigned i = 0; i < 48; i++) pre[TENQ_OFF_CHAIN + i] = (uint8_t)(i * 3u + 1u);
    pre[60] = 1;
    pre[TENQ_OFF_ALGO] = (uint8_t)TENQ_ALGORITHM_ID;
    for (unsigned i = 0; i < 48; i++) pre[TENQ_OFF_WORKREF + i] = (uint8_t)(0xa5u ^ i);
    for (unsigned i = 110; i < TENQ_OFF_NONCE; i++) pre[i] = (uint8_t)(i * 17u + 23u);
    for (unsigned i = 0; i < 32; i++) {
        pre[TENQ_OFF_NONCE + i] = (uint8_t)i;
        pre[TENQ_OFF_EXTRANONCE + i] = (uint8_t)(i * 5u);
    }
}

inline void set_counter(uint8_t pre[TENQ_POW_PREIMAGE_BYTES], uint64_t counter) {
    for (int i = 0; i < 8; i++) pre[TENQ_OFF_NONCE + i] = (uint8_t)(counter >> (8 * i));
}

struct Epoch {
    uint32_t id;
    tenq_profile p;
    uint8_t seed[64];
    std::vector<uint32_t> cache, data;
    Epoch(uint32_t profile, uint32_t epoch, bool dataset) : id(profile) {
        uint8_t pre[TENQ_POW_PREIMAGE_BYTES];
        fixture(pre);
        tenq_profile_get(id, &p);
        tenq_epoch_seed(id, pre + TENQ_OFF_CHAIN, epoch, seed);
        cache.resize(tenq_cache_words(id));
        tenq_cache_make(id, pre + TENQ_OFF_CHAIN, epoch, cache.data(), cache.size());
        if (dataset) {
            data.resize(tenq_dataset_words(id));
            tenq_dataset_make(id, cache.data(), cache.size(), seed, data.data(), data.size());
        }
    }
    void value(const uint8_t pre[TENQ_POW_PREIMAGE_BYTES], uint8_t out[32]) const {
        if (data.empty())
            tenq_evaluate_light(id, pre, seed, cache.data(), cache.size(), out);
        else
            tenq_evaluate(id, pre, seed, data.data(), data.size(), out);
    }
    uint64_t sa() const { return word(0); }
    uint64_t sb() const { return word(8); }
    uint64_t word(int at) const {
        uint64_t v = 0;
        for (int i = 0; i < 8; i++) v |= (uint64_t)seed[at + i] << (8 * i);
        return v;
    }
    uint32_t item_mask() const { return (uint32_t)(tenq_dataset_words(id) / TENQ_ITEM_WORDS - 1); }
    uint32_t cache_mask() const { return (uint32_t)(cache.size() / 32 - 1); }
};

// The kernel file with the epoch's round templates in place of their include.
inline std::string kernel_source(const char *path, const uint8_t seed[64]) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error(std::string("cannot read ") + path);
    std::stringstream text;
    text << in.rdbuf();
    std::string source = text.str();
    std::vector<char> templates(tenq_templates_c(seed, nullptr, 0) + 1);
    tenq_templates_c(seed, templates.data(), templates.size());
    const std::string include = "#include \"tenq_templates.h\"";
    const size_t at = source.find(include);
    if (at == std::string::npos) throw std::runtime_error("the kernel has no templates include");
    source.replace(at, include.size(), templates.data());
    return source;
}

// The seed kernel starts from a preimage with counter zero.
inline std::vector<uint64_t> job(const uint8_t pre[TENQ_POW_PREIMAGE_BYTES]) {
    uint8_t base[TENQ_POW_PREIMAGE_BYTES];
    std::memcpy(base, pre, sizeof base);
    set_counter(base, 0);
    std::vector<uint64_t> words(42);
    tenq_attempt_midstate(base, words.data(), words.data() + 25);
    return words;
}

inline std::vector<uint64_t> prefix() {
    std::vector<uint64_t> words(50);
    tenq_cshake_prefix_states(words.data());
    return words;
}

// The FNV-1a fold of `count` work values that tenq_cli digest prints.
inline void print_digest(const std::string &profile, const std::vector<uint32_t> &values, unsigned count) {
    uint64_t d = 0xcbf29ce484222325ull;
    const uint8_t *bytes = (const uint8_t *)values.data();
    for (size_t i = 0; i < (size_t)count * 32; i++) {
        d ^= bytes[i];
        d *= 0x100000001b3ull;
    }
    std::printf("digest profile=%s count=%u revision=%u value=%016llx\n", profile.c_str(), count, TENQ_SPEC_REVISION,
                (unsigned long long)d);
}

// Returns the number of GPU values that disagree with the CPU.
inline unsigned compare(const Epoch &e, const uint8_t pre[TENQ_POW_PREIMAGE_BYTES], uint64_t start,
                        const std::vector<uint32_t> &values, unsigned count) {
    unsigned bad = 0;
    uint8_t p[TENQ_POW_PREIMAGE_BYTES];
    std::memcpy(p, pre, sizeof p);
    for (unsigned n = 0; n < count; n++) {
        set_counter(p, start + n);
        uint8_t cpu[32];
        e.value(p, cpu);
        if (std::memcmp(cpu, &values[(size_t)n * 8], 32) != 0) {
            if (bad < 3) std::printf("  counter %llu: GPU %s, CPU %s\n", (unsigned long long)(start + n),
                                     hex((const uint8_t *)&values[(size_t)n * 8], 32).c_str(), hex(cpu, 32).c_str());
            bad++;
        }
    }
    return bad;
}

} // namespace tool
