// tenq_cli {selftest|digest|hash|bench|cache} [--profile test|bench|prod2g] [--count N]
#include "tenq_tool.hpp"
#include <atomic>
#include <cstdlib>
#include <thread>

namespace {

int run(int argc, char **argv) {
    const std::string cmd = argc > 1 ? argv[1] : "selftest";
    if (cmd != "selftest" && cmd != "digest" && cmd != "hash" && cmd != "cache" && cmd != "bench")
        throw std::runtime_error("unknown command " + cmd);
    std::string name = "test";
    unsigned count = 0;
    for (int i = 2; i < argc; ++i) {
        const std::string option = argv[i];
        if (i + 1 >= argc) throw std::runtime_error("missing value of " + option);
        const std::string value = argv[++i];
        if (option == "--profile") {
            name = value;
        } else if (option == "--count") {
            if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos)
                throw std::runtime_error("count must be a positive integer");
            const unsigned long long parsed = std::stoull(value);
            if (parsed == 0 || parsed > 1000000ull) throw std::runtime_error("count must be in 1..1000000");
            count = (unsigned)parsed;
        } else {
            throw std::runtime_error("unknown option " + option);
        }
    }
    const uint32_t id = tool::profile_of(name);
    double started = tool::seconds();
    tool::Epoch e(id, 7, false);
    std::printf("profile=%s cache=%llu MiB (%.2f s) dataset=%llu MiB rounds=%u reads=%u algorithm=0x%02x revision=%u\n",
                name.c_str(), (unsigned long long)(tenq_cache_bytes(id) >> 20), tool::seconds() - started,
                (unsigned long long)(tenq_dataset_bytes(id) >> 20), e.p.rounds, e.p.node_reads, TENQ_ALGORITHM_ID,
                TENQ_SPEC_REVISION);
    if (cmd == "cache") return 0;
    started = tool::seconds();
    e.data.resize(tenq_dataset_words(id));
    if (!tenq_dataset_make(id, e.cache.data(), e.cache.size(), e.seed, e.data.data(), e.data.size()))
        throw std::runtime_error("dataset construction failed");
    std::printf("dataset built in %.2f s\n", tool::seconds() - started);
    uint8_t pre[TENQ_POW_PREIMAGE_BYTES];
    tool::fixture(pre);

    if (cmd == "selftest") {
        uint8_t full[32], again[32], light[32], other[32];
        e.value(pre, full);
        e.value(pre, again);
        tenq_evaluate_light(id, pre, e.seed, e.cache.data(), e.cache.size(), light);
        int bad = std::memcmp(full, again, 32) != 0;
        bad += std::memcmp(full, light, 32) != 0;
        uint8_t changed[TENQ_POW_PREIMAGE_BYTES];
        for (unsigned at : {TENQ_OFF_NONCE, TENQ_OFF_EXTRANONCE + 31, TENQ_OFF_WORKREF}) {
            std::memcpy(changed, pre, sizeof changed);
            changed[at] ^= 1;
            e.value(changed, other);
            bad += std::memcmp(full, other, 32) == 0;
        }
        std::memcpy(changed, pre, sizeof changed);
        changed[TENQ_OFF_ALGO] = 0x02;
        bad += tenq_evaluate(id, changed, e.seed, e.data.data(), e.data.size(), other) != 0;
        bad += tenq_verify(id, pre, full, e.seed, e.data.data(), e.data.size(), nullptr) != 1;
        uint8_t digest[32];
        tenq_words_digest(e.data.data(), e.data.size(), digest);
        std::printf("%s value=%s\n      dataset_digest=%s\n", bad ? "FAIL" : "PASS", tool::hex(full, 32).c_str(),
                    tool::hex(digest, 32).c_str());
        return bad ? 1 : 0;
    }
    if (cmd == "digest") {
        const unsigned n = count ? count : 256;
        uint64_t d = 0xcbf29ce484222325ull;
        uint8_t p[TENQ_POW_PREIMAGE_BYTES], v[32];
        std::memcpy(p, pre, sizeof p);
        for (unsigned i = 0; i < n; i++) {
            tool::set_counter(p, i);
            e.value(p, v);
            for (int k = 0; k < 32; k++) {
                d ^= v[k];
                d *= 0x100000001b3ull;
            }
        }
        std::printf("digest profile=%s count=%u revision=%u value=%016llx\n", name.c_str(), n, TENQ_SPEC_REVISION,
                    (unsigned long long)d);
        return 0;
    }
    if (cmd == "hash") {
        uint8_t v[32];
        e.value(pre, v);
        std::printf("%s\n", tool::hex(v, 32).c_str());
        return 0;
    }
    const unsigned n = count ? count : 2000;
    for (unsigned threads : {1u, std::thread::hardware_concurrency()}) {
        if (!threads) continue;
        std::atomic<uint64_t> done{0};
        started = tool::seconds();
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < threads; t++)
            pool.emplace_back([&, t] {
                uint8_t p[TENQ_POW_PREIMAGE_BYTES], v[32];
                std::memcpy(p, pre, sizeof p);
                for (unsigned i = 0; i < n; i++) {
                    tool::set_counter(p, ((uint64_t)t << 32) | i);
                    e.value(p, v);
                }
                done += n;
            });
        for (auto &thread : pool) thread.join();
        const double s = tool::seconds() - started;
        std::printf("full  threads=%-3u %10.1f H/s %8.3f ms per hash\n", threads, done.load() / s, s * 1000.0 / done.load());
    }
    const unsigned light = n / 20 + 1;
    uint8_t p[TENQ_POW_PREIMAGE_BYTES], v[32];
    std::memcpy(p, pre, sizeof p);
    started = tool::seconds();
    for (unsigned i = 0; i < light; i++) {
        tool::set_counter(p, i);
        tenq_evaluate_light(id, p, e.seed, e.cache.data(), e.cache.size(), v);
    }
    const double s = tool::seconds() - started;
    std::printf("light threads=1   %10.1f H/s %8.3f ms per hash\n", light / s, s * 1000.0 / light);
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "tenq_cli: %s\n", error.what());
        return 3;
    }
}
