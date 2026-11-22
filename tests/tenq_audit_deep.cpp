#include "audit.hpp"
#include "tenq_audit.h"
#include <algorithm>
#include <map>
#include <set>

using namespace audit;

static void clear_hooks() { std::memset(&g_tenq_audit, 0, sizeof g_tenq_audit); }

static void output_structure(const Epoch &e) {
    std::printf("C. Output structure\n");
    const int N = 40000;
    std::vector<uint8_t> outs((size_t)N * 32);
    AUDIT_PARALLEL
    for (int n = 0; n < N; n++) e.value_at((uint64_t)n, &outs[(size_t)n * 32]);

    std::vector<unsigned> ones(256, 0);
    for (int n = 0; n < N; n++)
        for (unsigned b = 0; b < 256; b++) ones[b] += bit(&outs[(size_t)n * 32], b);
    double worst = 0;
    unsigned at = 0;
    for (unsigned b = 0; b < 256; b++) {
        const double z = (ones[b] - N / 2.0) / (0.5 * std::sqrt((double)N));
        if (std::fabs(z) > std::fabs(worst)) worst = z, at = b;
    }
    check("no individual output bit is biased", std::fabs(worst) < 4.5, fmt("worst z=%+.2f at bit %u of 256 (N=%d)", worst, at, N));

    worst = 0;
    at = 0;
    for (unsigned k = 1; k <= 11; k++) {
        unsigned hits = 0;
        for (int n = 0; n < N; n++) hits += leading_zeros(&outs[(size_t)n * 32]) >= k;
        const double p = std::pow(0.5, (double)k), z = (hits - N * p) / std::sqrt(N * p * (1 - p));
        if (std::fabs(z) > std::fabs(worst)) worst = z, at = k;
    }
    check("leading zeros follow 2^-k", std::fabs(worst) < 4.0, fmt("worst z=%+.2f at k=%u (k up to 11)", worst, at));

    std::map<uint64_t, unsigned> seen;
    unsigned collisions = 0;
    for (int n = 0; n < N; n++) {
        uint64_t t = 0;
        for (int i = 0; i < 6; i++) t = (t << 8) | outs[(size_t)n * 32 + i];
        collisions += ++seen[t] > 1;
    }
    const double expected = (double)N * (N - 1) / 2.0 / std::pow(2.0, 48);
    check("48-bit collisions match birthday model", collisions <= 3, fmt("%u observed, %.6f expected", collisions, expected));

    const unsigned inbits[] = {259 * 8, 259 * 8 + 7, 262 * 8 + 3, 266 * 8, 290 * 8 + 5, 291 * 8, 300 * 8 + 2, 322 * 8 + 7,
                               11 * 8, 40 * 8 + 4, 58 * 8 + 7, 62 * 8 + 1, 90 * 8, 109 * 8 + 6, 110 * 8, 157 * 8 + 3,
                               158 * 8 + 2, 205 * 8 + 7, 206 * 8 + 4, 217 * 8, 218 * 8 + 1, 258 * 8 + 6};
    const int inputs = (int)(sizeof inbits / sizeof inbits[0]), SAMP = 1500;
    std::vector<uint8_t> diff((size_t)inputs * SAMP * 32);
    AUDIT_PARALLEL
    for (int job = 0; job < inputs * SAMP; job++) {
        const unsigned in = inbits[job / SAMP];
        // Space counters out to avoid paired samples after low-bit flips.
        Rng rng{0x700000ull + job % SAMP};
        uint8_t a[PRE], b[PRE], va[32], vb[32];
        fixture(a);
        set_nonce(a, rng.next());
        std::memcpy(b, a, PRE);
        b[in >> 3] ^= (uint8_t)(0x80u >> (in & 7));
        e.value(a, va);
        e.value(b, vb);
        for (int i = 0; i < 32; i++) diff[(size_t)job * 32 + i] = (uint8_t)(va[i] ^ vb[i]);
    }
    double lo = 1, hi = 0;
    for (int in = 0; in < inputs; in++)
        for (unsigned ob = 0; ob < 256; ob++) {
            unsigned flips = 0;
            for (int n = 0; n < SAMP; n++) flips += bit(&diff[((size_t)in * SAMP + n) * 32], ob);
            lo = std::min(lo, (double)flips / SAMP);
            hi = std::max(hi, (double)flips / SAMP);
        }
    const double band = 5.5 * 0.5 / std::sqrt((double)SAMP);
    check("strict avalanche over input and output bits", lo > 0.5 - band && hi < 0.5 + band,
          fmt("%d x 256 cells: p in [%.4f, %.4f], band 0.5 +- %.4f", inputs, lo, hi, band));
}

static void exploit_shortcuts(const Epoch &e) {
    std::printf("\nE. Shortcuts shaped like exploits\n");
    const int EN = 12000;
    const unsigned THRESH = 5;
    double worst_corr = 0, worst_chi = 0;
    unsigned corr_round = 0, chi_round = 0;
    for (unsigned quarter = 1; quarter <= 4; quarter++) {
        const unsigned rd = e.p.rounds * quarter / 4 - 1;
        std::vector<uint32_t> probe((size_t)EN * 8);
        std::vector<uint8_t> hit(EN);
        AUDIT_PARALLEL
        for (int n = 0; n < EN; n++) {
            uint8_t v[32];
            clear_hooks();
            g_tenq_audit.probe_enable = 1;
            g_tenq_audit.probe_round = rd;
            e.value_at(300000ull + n, v);
            std::memcpy(&probe[(size_t)n * 8], g_tenq_audit.probe_out, 32);
            clear_hooks();
            hit[n] = leading_zeros(v) >= THRESH;
        }
        unsigned hits = 0;
        for (uint8_t h : hit) hits += h;
        const double ph = (double)hits / EN;
        double mx = 0;
        for (unsigned b = 0; b < 256; b++) {
            unsigned n1 = 0, h1 = 0;
            for (int n = 0; n < EN; n++) {
                const unsigned bb = (probe[(size_t)n * 8 + (b >> 5)] >> (b & 31)) & 1u;
                n1 += bb;
                h1 += bb & hit[n];
            }
            if (n1 == 0 || n1 == (unsigned)EN) continue;
            const double pb = (double)n1 / EN, den = std::sqrt(pb * (1 - pb) * ph * (1 - ph));
            if (den > 0) mx = std::max(mx, std::fabs(((double)h1 / EN - pb * ph) / den));
        }
        if (mx > worst_corr) worst_corr = mx, corr_round = rd;
        unsigned bn[256] = {}, bh[256] = {};
        for (int n = 0; n < EN; n++) {
            bn[probe[(size_t)n * 8] & 0xffu]++;
            bh[probe[(size_t)n * 8] & 0xffu] += hit[n];
        }
        double chi = 0;
        unsigned dof = 0;
        for (unsigned k = 0; k < 256; k++) {
            const double expected = bn[k] * ph;
            if (bn[k] < 20 || expected < 1.0) continue;
            chi += (bh[k] - expected) * (bh[k] - expected) / (expected * (1 - ph));
            dof++;
        }
        const double per = dof ? chi / dof : 0;
        if (per > worst_chi) worst_chi = per, chi_round = rd;
        std::printf("       round %3u (%3u%% done): hits %u/%d, max|corr| %.4f, chi2/dof %.2f\n", rd, quarter * 25, hits, EN, mx, per);
    }
    const double bound = 5.0 / std::sqrt((double)EN);
    check("partial state does not predict the outcome", worst_corr < bound,
          fmt("max|corr| %.4f at round %u, bound %.4f", worst_corr, corr_round, bound));
    check("no non-linear predictor in the probe byte", worst_chi < 1.5, fmt("worst chi2/dof %.2f at round %u", worst_chi, chi_round));
}

static void scratchpad_coverage(const Epoch &e) {
    const int HS = 48;
    std::vector<uint32_t> rd(TENQ_SCRATCH_WORDS), wr(TENQ_SCRATCH_WORDS), ever_r(TENQ_SCRATCH_WORDS, 0), ever_w(TENQ_SCRATCH_WORDS, 0);
    unsigned unread = 0, unwritten = 0;
    for (int n = 0; n < HS; n++) {
        std::fill(rd.begin(), rd.end(), 0);
        std::fill(wr.begin(), wr.end(), 0);
        uint8_t v[32];
        clear_hooks();
        g_tenq_audit.scratch_reads = rd.data();
        g_tenq_audit.scratch_writes = wr.data();
        e.value_at(660000ull + n, v);
        clear_hooks();
        for (uint32_t i = 0; i < TENQ_SCRATCH_WORDS; i++) {
            unread += !rd[i];
            unwritten += !wr[i];
            ever_r[i] += rd[i] != 0;
            ever_w[i] += wr[i] != 0;
        }
    }
    const double reads = (double)e.p.rounds * TENQ_LANES;
    const double exp_r = HS * TENQ_SCRATCH_WORDS * std::pow(1.0 - 1.0 / TENQ_SCRATCH_WORDS, reads);
    const double exp_w = HS * TENQ_SCRATCH_WORDS * std::pow(1.0 - 1.0 / TENQ_SCRATCH_LANE_WORDS, (double)e.p.rounds);
    check("per-hash coverage matches coupon collector",
          std::fabs(unread - exp_r) < 5 * std::sqrt(exp_r) + 1 && std::fabs(unwritten - exp_w) < 5 * std::sqrt(exp_w) + 1,
          fmt("over %d hashes: unread %u (exp %.1f), unwritten %u (exp %.1f)", HS, unread, exp_r, unwritten, exp_w));
    const auto never_r = std::count(ever_r.begin(), ever_r.end(), 0u), never_w = std::count(ever_w.begin(), ever_w.end(), 0u);
    check("no fixed dead region in the scratchpad", never_r == 0 && never_w == 0,
          fmt("over %d hashes: %d words never read, %d never written", HS, (int)never_r, (int)never_w));
    tenq_profile prod;
    tenq_profile_get(TENQ_PROFILE_PROD2G, &prod);
    info("prod2g words untouched per hash", fmt("%.2f unread, %.2f unwritten expected over %u rounds",
                                                TENQ_SCRATCH_WORDS * std::pow(1.0 - 1.0 / TENQ_SCRATCH_WORDS, (double)prod.rounds * TENQ_LANES),
                                                TENQ_SCRATCH_WORDS * std::pow(1.0 - 1.0 / TENQ_SCRATCH_LANE_WORDS, (double)prod.rounds), prod.rounds));
}

static void dataset_trace(Epoch &e) {
    const int HS = 200;
    const uint32_t rounds = e.p.rounds, items = e.items();
    std::vector<uint32_t> log((size_t)HS * rounds);
    std::vector<uint64_t> logged(HS);
    AUDIT_PARALLEL
    for (int n = 0; n < HS; n++) {
        uint8_t v[32];
        clear_hooks();
        g_tenq_audit.index_log = log.data() + (size_t)n * rounds;
        g_tenq_audit.log_cap = rounds;
        e.value_at(880000ull + n, v);
        logged[n] = g_tenq_audit.log_len;
        clear_hooks();
    }
    size_t repeats = 0;
    uint32_t largest = 0;
    bool complete = true;
    for (int n = 0; n < HS; n++) {
        const uint32_t *l = log.data() + (size_t)n * rounds;
        complete &= logged[n] == rounds;
        repeats += rounds - std::set<uint32_t>(l, l + rounds).size();
        largest = std::max(largest, *std::max_element(l, l + rounds));
    }
    const double expected = HS * (double)rounds * (rounds - 1) / 2.0 / items;
    check("index repeats within a hash match chance", std::fabs(repeats - expected) < 5 * std::sqrt(expected),
          fmt("%zu repeats in %d hashes of %u reads, %.1f expected", repeats, HS, rounds, expected));
    check("dataset trace has valid indices", complete && largest < items,
          fmt("every round logged, largest item %u of %u", largest, items));

    std::vector<uint32_t> one(rounds);
    uint8_t base[32];
    clear_hooks();
    g_tenq_audit.index_log = one.data();
    g_tenq_audit.log_cap = rounds;
    e.value_at(31337, base);
    clear_hooks();
    unsigned worst = 256;
    for (unsigned t = 0; t < 24; t++) {
        const size_t w = (size_t)one[t * rounds / 24] * TENQ_ITEM_WORDS + (t * 37) % TENQ_ITEM_WORDS;
        e.data[w] ^= 1u << (t % 32);
        uint8_t v[32];
        e.value_at(31337, v);
        e.data[w] ^= 1u << (t % 32);
        worst = std::min(worst, hamming(base, v));
    }
    check("every touched dataset bit reaches the output", worst > 90, fmt("min Hamming %u of 256 over 24 read items", worst));
}

static void degenerate_preimages(const Epoch &e) {
    bool ok = true;
    std::string detail;
    for (uint8_t fill : {(uint8_t)0x00, (uint8_t)0xff}) {
        uint8_t p[PRE], v[32];
        std::memset(p, fill, PRE);
        std::memcpy(p, "TRAI_POW_V1", 11);
        p[TENQ_OFF_ALGO] = (uint8_t)TENQ_ALGORITHM_ID;
        e.value(p, v);
        unsigned ones = 0;
        for (uint8_t b : v) ones += popcount(b);
        ok &= ones >= 90 && ones <= 166;
        detail += fmt("all 0x%02x: %u ones  ", fill, ones);
    }
    check("degenerate preimages give normal output", ok, detail);
}

int main() {
    Epoch e;
    std::printf("TenQ deep audit, %s profile: %u rounds\n\n", PROFILE_NAME, e.p.rounds);
    output_structure(e);
    exploit_shortcuts(e);
    std::printf("\nG. Scratchpad and dataset trace\n");
    scratchpad_coverage(e);
    dataset_trace(e);
    degenerate_preimages(e);
    return result("DEEP AUDIT");
}
