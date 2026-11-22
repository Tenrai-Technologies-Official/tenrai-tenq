// tenq_bench [profile] [per-thread] [repetitions] [max-threads] [json-path]
#include "../tools/tenq_tool.hpp"
#include <algorithm>
#include <atomic>
#include <fstream>
#include <iomanip>
#include <thread>

namespace {

unsigned number(const char *s, unsigned maximum) {
    const std::string text(s);
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
        throw std::runtime_error("invalid positive integer " + text);
    const unsigned long long value = std::stoull(text);
    if (value == 0 || value > maximum) throw std::runtime_error("integer out of range " + text);
    return (unsigned)value;
}

// work_value_fixture of epoch 7 in vectors/tenq_vectors.json
const char *expected(uint32_t id) {
    switch (id) {
    case TENQ_PROFILE_TEST: return "e55004fb44cc5b99b5efa4707f395c15eaad91faf187e27fe3fae0b5c5a5fd45";
    case TENQ_PROFILE_BENCH: return "0ed6b99198da438bab4b1f15649fbbeb7d45e4c776e6029aceed878e02d2fd8b";
    default: return "7d941b4df10e5f8b4d859189d40b7e4f871dfafa245279eb86f2f740b8218481";
    }
}

struct Sample {
    unsigned threads;
    std::vector<double> rates;
    double median;
};

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

int run(int argc, char **argv) {
    if (argc > 6) throw std::runtime_error("usage: tenq_bench [profile] [per-thread] [repetitions] [max-threads] [json-path]");
    const std::string name = argc > 1 ? argv[1] : "prod2g";
    const uint32_t id = tool::profile_of(name);
    const unsigned count = argc > 2 ? number(argv[2], 1000000) : 2000;
    const unsigned repetitions = argc > 3 ? number(argv[3], 100) : 3;
    const unsigned workers = argc > 4 ? number(argv[4], 1024) : std::max(1u, std::thread::hardware_concurrency());
    double started = tool::seconds();
    tool::Epoch e(id, 7, false);
    const double cache_seconds = tool::seconds() - started;
    started = tool::seconds();
    e.data.resize(tenq_dataset_words(id));
    if (!tenq_dataset_make(id, e.cache.data(), e.cache.size(), e.seed, e.data.data(), e.data.size()))
        throw std::runtime_error("dataset construction failed");
    const double dataset_seconds = tool::seconds() - started;
    uint8_t pre[TENQ_POW_PREIMAGE_BYTES], value[32];
    tool::fixture(pre);
    e.value(pre, value);
    if (tool::hex(value, 32) != expected(id)) throw std::runtime_error("the fixture value differs from the vectors");
    for (unsigned n = 0; n < 64; ++n) {
        uint8_t p[TENQ_POW_PREIMAGE_BYTES], full[32], light[32];
        std::memcpy(p, pre, sizeof p);
        tool::set_counter(p, n);
        e.value(p, full);
        tenq_evaluate_light(id, p, e.seed, e.cache.data(), e.cache.size(), light);
        if (std::memcmp(full, light, 32)) throw std::runtime_error("full and light differ");
    }
    std::printf("TenQ %s | profile=%s | threads<=%u\nsetup: cache=%.3f s dataset=%.3f s\nfixture and 64 full/light pairs agree\n",
                TENQ_VERSION_STRING, name.c_str(), workers, cache_seconds, dataset_seconds);
    std::vector<unsigned> thread_counts{1};
    for (unsigned n = 2; n < workers; n *= 2) thread_counts.push_back(n);
    if (workers > 1) thread_counts.push_back(workers);
    std::vector<Sample> samples;
    std::atomic<uint64_t> sink{0};
    for (unsigned threads : thread_counts) {
        Sample sample{threads, {}, 0};
        for (unsigned rep = 0; rep < repetitions; ++rep) {
            started = tool::seconds();
            std::vector<std::thread> pool;
            for (unsigned t = 0; t < threads; ++t)
                pool.emplace_back([&, t, rep] {
                    uint8_t p[TENQ_POW_PREIMAGE_BYTES], v[32];
                    std::memcpy(p, pre, sizeof p);
                    uint64_t digest = 0;
                    for (unsigned i = 0; i < count; ++i) {
                        tool::set_counter(p, ((uint64_t)(rep + 1) << 48) | ((uint64_t)t << 32) | i);
                        e.value(p, v);
                        digest ^= v[0];
                    }
                    sink.fetch_xor(digest);
                });
            for (auto &thread : pool) thread.join();
            sample.rates.push_back((double)threads * count / (tool::seconds() - started));
        }
        sample.median = median(sample.rates);
        std::printf("full: threads=%u median=%.1f H/s\n", threads, sample.median);
        samples.push_back(sample);
    }
    const unsigned light_count = std::max(16u, count / 40);
    std::vector<double> light_rates;
    for (unsigned rep = 0; rep < repetitions; ++rep) {
        started = tool::seconds();
        for (unsigned n = 0; n < light_count; ++n) {
            uint8_t p[TENQ_POW_PREIMAGE_BYTES], v[32];
            std::memcpy(p, pre, sizeof p);
            tool::set_counter(p, ((uint64_t)(rep + 1) << 48) | n);
            tenq_evaluate_light(id, p, e.seed, e.cache.data(), e.cache.size(), v);
            sink.fetch_xor(v[0]);
        }
        light_rates.push_back(light_count / (tool::seconds() - started));
    }
    const double light = median(light_rates);
    std::printf("light: threads=1 median=%.1f H/s (%.2f ms per hash)\n", light, 1000.0 / light);
    if (argc > 5) {
        std::ofstream f(argv[5]);
        if (!f) throw std::runtime_error("cannot write the JSON file");
        f << std::setprecision(12) << "{\n  \"version\": \"" << TENQ_VERSION_STRING << "\", \"spec_revision\": " << TENQ_SPEC_REVISION
          << ",\n  \"profile\": \"" << name << "\", \"epoch\": 7,\n  \"cache_bytes\": " << tenq_cache_bytes(id)
          << ", \"dataset_bytes\": " << tenq_dataset_bytes(id) << ",\n  \"per_thread\": " << count
          << ", \"repetitions\": " << repetitions << ",\n  \"cache_seconds\": " << cache_seconds
          << ", \"dataset_seconds\": " << dataset_seconds << ",\n  \"full\": [\n";
        for (size_t i = 0; i < samples.size(); ++i) {
            f << "    {\"threads\": " << samples[i].threads << ", \"median_hps\": " << samples[i].median << ", \"samples_hps\": [";
            for (size_t j = 0; j < samples[i].rates.size(); ++j) f << (j ? ", " : "") << samples[i].rates[j];
            f << "]}" << (i + 1 == samples.size() ? "\n" : ",\n");
        }
        f << "  ],\n  \"light\": {\"threads\": 1, \"median_hps\": " << light << "}\n}\n";
    }
    std::printf("checksum=%016llx\n", (unsigned long long)sink.load());
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "tenq_bench: %s\n", error.what());
        return 2;
    }
}
