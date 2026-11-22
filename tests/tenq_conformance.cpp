// tenq_conformance <vectors> [--production] [--production-dataset]
#include "json.hpp"
#include "tenq.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;

static void check(bool ok, const std::string &what) {
    if (!ok) {
        std::printf("  FAIL %s\n", what.c_str());
        failures++;
    }
}

static std::string hex(const uint8_t *p, size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; i++) {
        s += digits[p[i] >> 4];
        s += digits[p[i] & 15];
    }
    return s;
}

static void fixture(uint8_t p[TENQ_POW_PREIMAGE_BYTES]) {
    std::memset(p, 0, TENQ_POW_PREIMAGE_BYTES);
    std::memcpy(p, "TRAI_POW_V1", 11);
    for (unsigned i = 0; i < 48; i++) p[TENQ_OFF_CHAIN + i] = (uint8_t)(i * 3u + 1u);
    p[59] = 0;
    p[60] = 1;
    p[TENQ_OFF_ALGO] = (uint8_t)TENQ_ALGORITHM_ID;
    for (unsigned i = 0; i < 48; i++) p[TENQ_OFF_WORKREF + i] = (uint8_t)(0xa5u ^ i);
    for (unsigned i = 110; i < TENQ_OFF_NONCE; i++) p[i] = (uint8_t)(i * 17u + 23u);
    for (unsigned i = 0; i < 32; i++) {
        p[TENQ_OFF_NONCE + i] = (uint8_t)i;
        p[TENQ_OFF_EXTRANONCE + i] = (uint8_t)(i * 5u);
    }
}

static void profile_matches(const json::Value &entry, bool dataset) {
    const std::string name = entry["name"].str();
    const uint32_t id = (uint32_t)std::stoul(entry["id"].str(), nullptr, 16);
    tenq_profile p;
    check(tenq_profile_get(id, &p) == 1, name + " is a profile");
    check(entry["cache_bytes"].u64() == tenq_cache_bytes(id), name + " cache size");
    check(entry["dataset_bytes"].u64() == tenq_dataset_bytes(id), name + " dataset size");
    check(entry["node_reads"].u64() == p.node_reads && entry["rounds"].u64() == p.rounds, name + " reads and rounds");
    uint8_t base[TENQ_POW_PREIMAGE_BYTES];
    fixture(base);
    size_t values = 0;
    for (const json::Value &epoch : entry["epochs"].items) {
        const uint32_t number = (uint32_t)epoch["epoch"].u64();
        const std::string at = name + " epoch " + std::to_string(number);
        uint8_t seed[64];
        check(tenq_epoch_seed(id, base + TENQ_OFF_CHAIN, number, seed) == 1, at + " seed");
        check(hex(seed, 64) == epoch["epoch_seed"].str(), at + " epoch seed");
        std::vector<uint32_t> cache(tenq_cache_words(id));
        check(tenq_cache_make(id, base + TENQ_OFF_CHAIN, number, cache.data(), cache.size()) == 1, at + " cache");
        uint8_t digest[32];
        tenq_words_digest(cache.data(), cache.size(), digest);
        check(hex(digest, 32) == epoch["cache_digest"].str(), at + " cache digest");
        std::vector<uint32_t> data;
        const bool full = dataset && epoch.fields.count("dataset_digest");
        if (full) {
            data.resize(tenq_dataset_words(id));
            check(tenq_dataset_make(id, cache.data(), cache.size(), seed, data.data(), data.size()) == 1, at + " dataset");
            tenq_words_digest(data.data(), data.size(), digest);
            check(hex(digest, 32) == epoch["dataset_digest"].str(), at + " dataset digest");
        }
        auto value = [&](const uint8_t *pre) {
            uint8_t light[32], whole[32];
            check(tenq_evaluate_light(id, pre, seed, cache.data(), cache.size(), light) == 1, at + " light");
            if (full) {
                check(tenq_evaluate(id, pre, seed, data.data(), data.size(), whole) == 1, at + " full");
                check(std::memcmp(light, whole, 32) == 0, at + " full equals light");
            }
            values++;
            return hex(light, 32);
        };
        check(value(base) == epoch["work_value_fixture"].str(), at + " fixture value");
        for (const json::Value &c : epoch["values"].items) {
            uint8_t pre[TENQ_POW_PREIMAGE_BYTES];
            std::memcpy(pre, base, sizeof pre);
            const uint64_t nonce = std::stoull(c["nonce"].str());
            for (int i = 0; i < 8; i++) pre[TENQ_OFF_NONCE + i] = (uint8_t)(nonce >> (8 * i));
            pre[TENQ_OFF_EXTRANONCE + 31] ^= (uint8_t)c["extranonce_xor"].u64();
            check(value(pre) == c["value"].str(), at + " nonce " + c["nonce"].str());
        }
    }
    std::printf("  %s: %zu values over %zu epochs%s\n", name.c_str(), values, entry["epochs"].items.size(),
                dataset ? ", full and light" : ", light");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        std::printf("usage: tenq_conformance <vectors> [--production] [--production-dataset]\n");
        return 2;
    }
    bool production = false, production_dataset = false;
    for (int i = 2; i < argc; i++) {
        production |= std::strcmp(argv[i], "--production") == 0;
        production_dataset |= std::strcmp(argv[i], "--production-dataset") == 0;
    }
    try {
        const json::Value file = json::load(argv[1]);
        check(file["pow_algorithm_id"].u64() == TENQ_ALGORITHM_ID, "algorithm id");
        check(file["spec_revision"].u64() == TENQ_SPEC_REVISION, "spec revision");
        std::printf("TenQ conformance against %s\n", argv[1]);
        for (const json::Value &entry : file["profiles"].items) {
            const std::string name = entry["name"].str();
            if (name == "prod2g" && !production && !production_dataset) continue;
            profile_matches(entry, name != "prod2g" || production_dataset);
        }
    } catch (const std::exception &error) {
        std::printf("  FAIL %s\n", error.what());
        return 1;
    }
    std::printf(failures ? "%d failures\n" : "all checks pass\n", failures);
    return failures ? 1 : 0;
}
