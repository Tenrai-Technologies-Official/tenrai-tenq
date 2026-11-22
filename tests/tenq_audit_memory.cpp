// tenq_audit_memory [bench|prod2g]
#include "audit.hpp"
#include <algorithm>
#ifdef _OPENMP
#include <omp.h>
#endif
#include <unordered_set>

using namespace audit;

static double entropy8(const uint64_t hist[256], uint64_t total) {
    double h = 0;
    for (int i = 0; i < 256; i++)
        if (hist[i]) h -= (double)hist[i] / total * std::log2((double)hist[i] / total);
    return h;
}

struct Stats {
    uint64_t hist[256] = {};
    uint64_t zero_words = 0, bytes = 0, ones = 0;
    double serial_corr = 0;
};

static Stats scan(const std::vector<uint32_t> &d) {
    Stats s;
    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    for (size_t i = 0; i < d.size(); i++) {
        const uint32_t w = d[i];
        s.zero_words += w == 0;
        for (int k = 0; k < 4; k++) s.hist[(w >> (8 * k)) & 0xff]++;
        s.ones += popcount(w);
        if (i + 1 < d.size()) {
            const double x = w, y = d[i + 1];
            sx += x, sy += y, sxx += x * x, syy += y * y, sxy += x * y;
        }
    }
    const double n = (double)d.size() - 1;
    s.bytes = (uint64_t)d.size() * 4;
    const double den = std::sqrt((n * sxx - sx * sx) * (n * syy - sy * sy));
    s.serial_corr = den > 0 ? (n * sxy - sx * sy) / den : 0;
    return s;
}

int main(int argc, char **argv) {
    const bool prod = argc > 1 && std::string(argv[1]) == "prod2g";
    const uint32_t id = prod ? TENQ_PROFILE_PROD2G : TENQ_PROFILE_BENCH;
    uint8_t pre[PRE], es7[64], es8[64];
    fixture(pre);
    tenq_epoch_seed(id, pre + TENQ_OFF_CHAIN, 7, es7);
    tenq_epoch_seed(id, pre + TENQ_OFF_CHAIN, 8, es8);
    const size_t cw = (size_t)tenq_cache_words(id), dw = (size_t)tenq_dataset_words(id);
    std::printf("TenQ memory audit, %s: cache %.0f MiB, dataset %.0f MiB\n\n", prod ? "prod2g" : "bench", cw * 4 / 1048576.0,
                dw * 4 / 1048576.0);
    std::vector<uint32_t> cache(cw), ds(dw);
    if (!tenq_cache_make(id, pre + TENQ_OFF_CHAIN, 7, cache.data(), cw) || !tenq_dataset_make(id, cache.data(), cw, es7, ds.data(), dw))
        return 2;

    std::printf("M. Contents\n");
    const Stats sd = scan(ds), sc = scan(cache);
    check("dataset holds no zero words", sd.zero_words <= (uint64_t)(dw / 4294967296.0) + 8,
          fmt("%llu of %zu words are zero (%.4f expected)", (unsigned long long)sd.zero_words, dw, dw / 4294967296.0));
    check("cache holds no zero words", sc.zero_words <= (uint64_t)(cw / 4294967296.0) + 4,
          fmt("%llu of %zu words are zero", (unsigned long long)sc.zero_words, cw));
    const double hd = entropy8(sd.hist, sd.bytes), hc = entropy8(sc.hist, sc.bytes);
    check("dataset byte entropy is maximal", hd > 7.9999, fmt("%.6f bits per byte (max 8)", hd));
    check("cache byte entropy is maximal", hc > 7.9999, fmt("%.6f bits per byte", hc));
    const double each = sd.bytes / 256.0;
    double chi = 0;
    for (uint64_t c : sd.hist) chi += (c - each) * (c - each) / each;
    check("dataset byte histogram is uniform", chi > 142.0 && chi < 368.0, fmt("chi2=%.1f over 255 dof (5 sd band 142..368)", chi));
    const double bits = sd.bytes * 8.0, ones = sd.ones / bits;
    check("dataset bit balance is 0.5", std::fabs(ones - 0.5) < 5 * 0.5 / std::sqrt(bits), fmt("ones = %.7f", ones));
    const double se = 1.0 / std::sqrt((double)dw);
    check("adjacent dataset words are uncorrelated", std::fabs(sd.serial_corr) < 4.0 * se,
          fmt("corr = %+.6f = %.2f sd over %zu words", sd.serial_corr, sd.serial_corr / se, dw));

    std::printf("\nC. Incompressibility\n");
    {
        const size_t nodes = dw / 32, samples = std::min<size_t>(nodes, 4000000);
        std::unordered_set<uint64_t> seen;
        seen.reserve(samples * 2);
        size_t dup = 0;
        for (size_t i = 0; i < samples; i++) {
            const uint32_t *n = &ds[(i * nodes / samples) * 32];
            uint64_t key = 0xcbf29ce484222325ull;
            for (int w = 0; w < 32; w++) key = (key ^ n[w]) * 0x100000001b3ull;
            dup += !seen.insert(key).second;
        }
        check("dataset nodes are distinct", dup == 0, fmt("%zu duplicates in %zu sampled nodes", dup, samples));
    }
    {
        const size_t samples = std::min<size_t>(dw / 2, 30000000);
        std::unordered_set<uint64_t> blocks;
        blocks.reserve(samples * 2);
        size_t rep = 0;
        for (size_t i = 0; i < samples; i++) rep += !blocks.insert(((uint64_t)ds[2 * i + 1] << 32) | ds[2 * i]).second;
        const double expected = (double)samples * (samples - 1) / 2.0 / 18446744073709551616.0;
        check("no repeating 8-byte blocks", rep <= (size_t)(expected * 6.0) + 2,
              fmt("%zu repeats in %zu blocks (%.4f expected by birthday)", rep, samples, expected));
    }
    {
        const size_t samples = std::min<size_t>(sd.bytes, 400000000ull);
        std::vector<uint32_t> pairs(65536, 0);
        const uint8_t *b = (const uint8_t *)ds.data();
        for (size_t i = 0; i + 1 < samples; i++) pairs[((size_t)b[i] << 8) | b[i + 1]]++;
        const double total = (double)(samples - 1);
        double h2 = 0;
        for (uint32_t c : pairs)
            if (c) h2 -= c / total * std::log2(c / total);
        const double bias = 65535.0 / (2.0 * total * std::log(2.0)), expect = 16.0 - bias;
        check("byte-pair entropy matches random data", std::fabs(h2 - expect) < 0.0002,
              fmt("%.6f vs %.6f expected for random (%zu MB)", h2, expect, samples / 1000000));
    }

    std::printf("\nD. Generation\n");
    {
        std::vector<uint32_t> again(dw);
#ifdef _OPENMP
        const int saved = omp_get_max_threads();
        omp_set_num_threads(1);
#endif
        tenq_dataset_make(id, cache.data(), cw, es7, again.data(), dw);
#ifdef _OPENMP
        omp_set_num_threads(saved);
#endif
        check("dataset is thread-count independent", again == ds, "1 thread against all threads, word for word");
    }
    {
        std::vector<uint32_t> c2(cw);
        tenq_cache_make(id, pre + TENQ_OFF_CHAIN, 7, c2.data(), cw);
        check("cache rebuild is reproducible", c2 == cache, "a second build is identical");
    }
    {
        std::vector<uint32_t> c8(cw);
        tenq_cache_make(id, pre + TENQ_OFF_CHAIN, 8, c8.data(), cw);
        const size_t nodes = dw / 32, samples = std::min<size_t>(nodes, 20000);
        size_t same = 0;
        double hsum = 0;
        for (size_t i = 0; i < samples; i++) {
            const uint32_t idx = (uint32_t)(i * nodes / samples);
            uint32_t n8[32];
            tenq_dataset_node_checked(id, c8.data(), cw, es8, idx, n8);
            same += std::memcmp(n8, &ds[(size_t)idx * 32], 128) == 0;
            for (int w = 0; w < 32; w++) hsum += popcount(n8[w] ^ ds[(size_t)idx * 32 + w]);
        }
        check("epoch step changes every node", same == 0,
              fmt("%zu of %zu nodes unchanged, mean Hamming %.1f of 1024", same, samples, hsum / samples));
    }
    {
        const size_t nodes = dw / 32;
        size_t bad = 0;
        for (size_t i = 0; i < 5000; i++) {
            const uint32_t idx = (uint32_t)(i * 2654435761ull % nodes);
            uint32_t n[32];
            bad += !tenq_dataset_node_checked(id, cache.data(), cw, es7, idx, n) || std::memcmp(n, &ds[(size_t)idx * 32], 128);
        }
        check("on-demand nodes match the dataset", bad == 0, fmt("%zu mismatches over 5000 random nodes", bad));
    }
    return result("MEMORY AUDIT");
}
