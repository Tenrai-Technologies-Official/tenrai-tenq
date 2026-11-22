// tenq_stability [count]
#include "tenq.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

int main(int argc, char **argv) {
    const uint32_t count = argc > 1 ? (uint32_t)std::strtoul(argv[1], nullptr, 10) : 4096;
    const uint32_t id = TENQ_PROFILE_TEST;
    uint8_t chain[48], seed[64];
    std::memset(chain, 0x33, 48);
    tenq_epoch_seed(id, chain, 3, seed);
    std::vector<uint32_t> cache(tenq_cache_words(id)), data(tenq_dataset_words(id));
    tenq_cache_make(id, chain, 3, cache.data(), cache.size());
    tenq_dataset_make(id, cache.data(), cache.size(), seed, data.data(), data.size());

    auto value = [&](uint32_t counter, uint8_t out[32], bool light) {
        uint8_t pre[TENQ_POW_PREIMAGE_BYTES] = {};
        std::memcpy(pre, "TRAI_POW_V1", 11);
        std::memcpy(pre + TENQ_OFF_CHAIN, chain, 48);
        pre[TENQ_OFF_ALGO] = (uint8_t)TENQ_ALGORITHM_ID;
        for (int i = 0; i < 4; i++) pre[TENQ_OFF_NONCE + i] = (uint8_t)(counter >> (8 * i));
        return light ? tenq_evaluate_light(id, pre, seed, cache.data(), cache.size(), out)
                     : tenq_evaluate(id, pre, seed, data.data(), data.size(), out);
    };

    std::vector<uint8_t> alone((size_t)count * 32);
    for (uint32_t c = 0; c < count; c++) value(c, &alone[(size_t)c * 32], false);

    const unsigned threads = std::thread::hardware_concurrency() ? std::thread::hardware_concurrency() : 4;
    std::vector<uint8_t> shared((size_t)count * 32);
    std::vector<int> failed(threads);
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; t++)
        pool.emplace_back([&, t] {
            for (uint32_t c = t; c < count; c += threads)
                if (!value(c, &shared[(size_t)c * 32], (c & 7) == 0)) failed[t] = 1;
        });
    for (auto &thread : pool) thread.join();
    int bad = 0;
    for (int f : failed) bad += f;
    bad += alone != shared;
    std::printf("%u counters on %u threads, every eighth light: %s\n", count, threads, bad ? "MISMATCH" : "identical");
    return bad ? 1 : 0;
}
