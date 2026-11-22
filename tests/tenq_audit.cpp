#include "audit.hpp"
#include "tenq_audit.h"
#include <algorithm>
#include <set>

using namespace audit;

static void clear_hooks() { std::memset(&g_tenq_audit, 0, sizeof g_tenq_audit); }

static void output_distribution(const Epoch &e) {
    std::printf("A. Output distribution\n");
    const int N = 20000;
    std::vector<uint8_t> outs((size_t)N * 32);
    AUDIT_PARALLEL
    for (int n = 0; n < N; n++) e.value_at((uint64_t)n, &outs[(size_t)n * 32]);

    std::vector<unsigned> bins(256 * 32, 0);
    unsigned long long ones = 0;
    for (int n = 0; n < N; n++)
        for (int i = 0; i < 32; i++) {
            bins[i * 256 + outs[(size_t)n * 32 + i]]++;
            ones += popcount(outs[(size_t)n * 32 + i]);
        }
    const double expected = N / 256.0;
    double first = 0, worst = 0;
    for (int i = 0; i < 32; i++) {
        double chi = 0;
        for (int b = 0; b < 256; b++) chi += (bins[i * 256 + b] - expected) * (bins[i * 256 + b] - expected) / expected;
        if (i == 0) first = chi;
        worst = std::max(worst, chi);
    }
    check("first-byte uniformity", first > 142.0 && first < 368.0, fmt("chi2=%.1f (255 dof, 5 sd band 142..368)", first));
    check("all byte positions uniform", worst < 400.0, fmt("worst of 32 byte positions chi2=%.1f", worst));
    const double bits = (double)N * 256, frac = ones / bits;
    check("monobit balance", std::fabs(frac - 0.5) < 5 * 0.5 / std::sqrt(bits), fmt("ones=%.5f (expect 0.5)", frac));

    const int AV = 4000;
    std::vector<unsigned> h(AV);
    AUDIT_PARALLEL
    for (int n = 0; n < AV; n++) {
        uint8_t a[PRE], b[PRE], va[32], vb[32];
        fixture(a);
        set_nonce(a, (uint64_t)n);
        std::memcpy(b, a, PRE);
        b[TENQ_OFF_NONCE + (n % 32)] ^= (uint8_t)(1u << (n % 8));
        e.value(a, va);
        e.value(b, vb);
        h[n] = hamming(va, vb);
    }
    double mean = 0;
    for (unsigned x : h) mean += x;
    mean /= AV;
    const unsigned lo = *std::min_element(h.begin(), h.end()), hi = *std::max_element(h.begin(), h.end());
    check("avalanche, 1-bit nonce flip", std::fabs(mean - 128) < 5 * 8 / std::sqrt((double)AV) && lo > 80 && hi < 176,
          fmt("mean=%.2f of 256 (min %u, max %u)", mean, lo, hi));
}

static unsigned fault(const Epoch &e, const uint8_t base[32], uint32_t round, uint32_t lane, uint32_t reg, uint32_t mask,
                      bool scratch) {
    uint8_t v[32];
    clear_hooks();
    g_tenq_audit.at_round = round;
    g_tenq_audit.lane = lane;
    g_tenq_audit.reg = reg;
    g_tenq_audit.xor_mask = mask;
    g_tenq_audit.target_scratch = scratch;
    e.value_at(12345, v);
    clear_hooks();
    return hamming(base, v);
}

static void injected_faults(const Epoch &e) {
    std::printf("\nB. Faults injected into the rounds\n");
    const int rounds = (int)e.p.rounds;
    uint8_t base[32];
    clear_hooks();
    e.value_at(12345, base);

    std::vector<uint32_t> masks(rounds);
    Rng rng{0x12345678};
    for (auto &m : masks) m = (uint32_t)rng.next() | 0x80000000u;
    std::vector<unsigned> h(rounds), lsb(rounds);
    AUDIT_PARALLEL
    for (int rd = 0; rd < rounds; rd++) {
        h[rd] = fault(e, base, rd, rd % 32, rd % 16, masks[rd], false);
        lsb[rd] = fault(e, base, rd, rd % 32, rd % 16, 1, false);
    }
    const auto low = std::min_element(h.begin(), h.end());
    double sum = 0;
    for (unsigned x : h) sum += x;
    check("every round influences the output", *low > 90,
          fmt("all %d rounds: min=%u (round %d) mean=%.1f max=%u", rounds, *low, (int)(low - h.begin()), sum / rounds,
              *std::max_element(h.begin(), h.end())));
    const auto absorbed = std::count(lsb.begin(), lsb.end(), 0u);
    info("single-LSB faults absorbed", fmt("%d of %d rounds", (int)absorbed, rounds));

    const int probes = rounds / 4;
    std::vector<unsigned> s(probes);
    AUDIT_PARALLEL
    for (int k = 0; k < probes; k++) s[k] = fault(e, base, 4 * k, (4 * k * 37) % TENQ_SCRATCH_WORDS, 0, 1, true);
    double ssum = 0;
    for (unsigned x : s) ssum += x;
    check("scratchpad contents are load-bearing", *std::min_element(s.begin(), s.end()) > 90,
          fmt("min=%u mean=%.1f over %d probes", *std::min_element(s.begin(), s.end()), ssum / probes, probes));

    uint8_t v[32];
    clear_hooks();
    g_tenq_audit.disable_scratch_write = 1;
    e.value_at(12345, v);
    clear_hooks();
    check("disabled scratch writes alter outputs", hamming(base, v) > 90,
          fmt("omitting writes changes %u of 256 bits", hamming(base, v)));
}

static void index_spread(const Epoch &e) {
    const int hashes = 400;
    const uint32_t rounds = e.p.rounds, items = e.items();
    std::vector<uint32_t> log((size_t)hashes * rounds);
    std::vector<uint64_t> logged(hashes);
    AUDIT_PARALLEL
    for (int n = 0; n < hashes; n++) {
        uint8_t v[32];
        clear_hooks();
        g_tenq_audit.index_log = log.data() + (size_t)n * rounds;
        g_tenq_audit.log_cap = rounds;
        e.value_at(900000 + (uint64_t)n, v);
        logged[n] = g_tenq_audit.log_len;
        clear_hooks();
    }
    std::set<uint32_t> distinct;
    unsigned octile[8] = {};
    uint64_t total = 0;
    for (int n = 0; n < hashes; n++)
        for (uint64_t i = 0; i < logged[n]; i++) {
            const uint32_t ix = log[(size_t)n * rounds + i];
            distinct.insert(ix);
            octile[(uint64_t)ix * 8 / items]++;
            total++;
        }
    const double each = total / 8.0;
    double chi = 0;
    for (unsigned o : octile) chi += (o - each) * (o - each) / each;
    check("dataset indices spread uniformly", total == (uint64_t)hashes * rounds && chi < 24.3,
          fmt("%llu accesses, octile chi2=%.1f (7 dof)", (unsigned long long)total, chi));
    const double expected = items * (1.0 - std::exp(-(double)total / items)), ratio = distinct.size() / expected;
    check("index chain matches uniform random", ratio > 0.99 && ratio < 1.01,
          fmt("%zu distinct vs %.0f expected for uniform random (%.4fx)", distinct.size(), expected, ratio));
}

int main() {
    const Epoch e;
    std::printf("TenQ audit, %s profile: %.0f MiB dataset, %u rounds\n\n", PROFILE_NAME, e.data.size() * 4 / 1048576.0, e.p.rounds);
    output_distribution(e);
    injected_faults(e);
    index_spread(e);

    uint8_t full[32], light[32];
    e.value_at(777, full);
    uint8_t pre[PRE];
    fixture(pre);
    set_nonce(pre, 777);
    tenq_evaluate_light(PROFILE, pre, e.seed, e.cache.data(), e.cache.size(), light);
    check("light path is bit-identical", std::memcmp(full, light, 32) == 0, "cache only equals the full dataset");
    return result("AUDIT");
}
