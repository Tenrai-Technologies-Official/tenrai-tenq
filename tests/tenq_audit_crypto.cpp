#include "audit.hpp"
#include "tenq_audit.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <set>
#include <thread>

using namespace audit;

static void clear_hooks() { std::memset(&g_tenq_audit, 0, sizeof g_tenq_audit); }

static void internal_state(const Epoch &e) {
    std::printf("S. Internal state\n");
    std::vector<unsigned> zero(400, 0);
    AUDIT_PARALLEL
    for (int n = 0; n < 400; n++) {
        uint8_t v[32];
        clear_hooks();
        g_tenq_audit.probe_enable = 1;
        g_tenq_audit.probe_round = (n * 7) % e.p.rounds;
        e.value_at(100000ull + n, v);
        for (uint32_t w : g_tenq_audit.probe_out) zero[n] += w == 0;
        clear_hooks();
    }
    unsigned zero_folds = 0;
    for (unsigned z : zero) zero_folds += z;
    uint8_t base[32];
    clear_hooks();
    e.value_at(4242, base);
    std::set<std::string> responses;
    unsigned closest = 256;
    for (uint32_t lane = 0; lane < TENQ_LANES; lane++) {
        uint8_t v[32];
        clear_hooks();
        g_tenq_audit.at_round = 3;
        g_tenq_audit.lane = lane;
        g_tenq_audit.xor_mask = 0x9e3779b9u;
        e.value_at(4242, v);
        closest = std::min(closest, hamming(base, v));
        responses.insert(std::string((const char *)v, 32));
    }
    clear_hooks();
    check("lanes never collapse", zero_folds == 0 && responses.size() == TENQ_LANES,
          fmt("%zu distinct lane responses of %u, min Hamming %u, %u zero folds", responses.size(), TENQ_LANES, closest,
              zero_folds));

    const int NS = 3000;
    std::vector<uint32_t> folds((size_t)NS * 8);
    AUDIT_PARALLEL
    for (int n = 0; n < NS; n++) {
        uint8_t v[32];
        clear_hooks();
        g_tenq_audit.probe_enable = 1;
        g_tenq_audit.probe_round = e.p.rounds - 1;
        e.value_at(200000ull + n, v);
        std::memcpy(&folds[(size_t)n * 8], g_tenq_audit.probe_out, 32);
        clear_hooks();
    }
    const std::set<uint32_t> seen(folds.begin(), folds.end());
    const auto zeros = (unsigned)std::count(folds.begin(), folds.end(), 0u);
    const size_t drawn = folds.size();
    check("no entropy loss in the folded state", seen.size() + 3 >= drawn && zeros == 0,
          fmt("%zu distinct of %zu draws, %u zero words", seen.size(), drawn, zeros));

    uint8_t ref[32];
    e.value_at(999, ref);
    const unsigned threads = std::max(2u, std::thread::hardware_concurrency());
    std::atomic<unsigned> bad{0};
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; t++)
        pool.emplace_back([&] {
            for (int i = 0; i < 200; i++) {
                uint8_t v[32];
                e.value_at(999, v);
                if (std::memcmp(v, ref, 32)) bad++;
            }
        });
    for (auto &t : pool) t.join();
    check("evaluation is thread safe", bad == 0, fmt("%u threads x 200 evaluations, %u mismatches", threads, bad.load()));
}

static bool multiplies(uint32_t op) { return op == 3 || op == 5 || op == 6 || op == 10 || op == 13; }

static void work_per_attempt(const Epoch &e) {
    std::printf("\nT. Work per attempt\n");
    tenq_ins tpl[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS];
    tenq_templates(e.seed, tpl);
    unsigned cost[TENQ_TEMPLATES] = {};
    for (uint32_t t = 0; t < TENQ_TEMPLATES; t++)
        for (uint32_t k = 0; k < TENQ_TEMPLATE_OPS; k++) cost[t] += multiplies(tpl[t * TENQ_TEMPLATE_OPS + k].op);

    const int N = 8000;
    const uint32_t rounds = e.p.rounds;
    std::vector<uint32_t> log((size_t)N * rounds);
    AUDIT_PARALLEL
    for (int n = 0; n < N; n++) {
        uint8_t v[32];
        clear_hooks();
        g_tenq_audit.template_log = log.data() + (size_t)n * rounds;
        g_tenq_audit.log_cap = rounds;
        e.value_at(500000 + (uint64_t)n, v);
        clear_hooks();
    }
    std::vector<double> freq(TENQ_TEMPLATES, 0), pairs(TENQ_TEMPLATES * TENQ_TEMPLATES, 0), first(N), second(N);
    for (int n = 0; n < N; n++) {
        const uint32_t *t = log.data() + (size_t)n * rounds;
        first[n] = second[n] = 0;
        for (uint32_t r = 0; r < rounds; r++) {
            freq[t[r]]++;
            if (r) pairs[t[r - 1] * TENQ_TEMPLATES + t[r]]++;
            (r < rounds / 2 ? first[n] : second[n]) += cost[t[r]];
        }
    }
    const double ef = (double)N * rounds / TENQ_TEMPLATES, ep = (double)N * (rounds - 1) / (TENQ_TEMPLATES * TENQ_TEMPLATES);
    double cf = 0, cp = 0;
    for (double f : freq) cf += (f - ef) * (f - ef) / ef;
    for (double f : pairs) cp += (f - ep) * (f - ep) / ep;
    check("template choice is uniform", cf < 15 + 5 * std::sqrt(30.0) && cp > 142 && cp < 368,
          fmt("frequencies chi2=%.1f (15 dof), consecutive pairs chi2=%.1f (255 dof)", cf, cp));

    double mf = 0, ms = 0;
    for (int n = 0; n < N; n++) mf += first[n], ms += second[n];
    mf /= N;
    ms /= N;
    double sf = 0, ss = 0, cov = 0;
    for (int n = 0; n < N; n++) {
        sf += (first[n] - mf) * (first[n] - mf);
        ss += (second[n] - ms) * (second[n] - ms);
        cov += (first[n] - mf) * (second[n] - ms);
    }
    const double corr = cov / std::sqrt(sf * ss), bound = 4.0 / std::sqrt((double)N);
    check("remaining work is unpredictable from work done", std::fabs(corr) < bound,
          fmt("corr(first half, second half) = %+.4f over %d attempts, bound %.4f", corr, N, bound));
    std::vector<double> total(N);
    for (int n = 0; n < N; n++) total[n] = first[n] + second[n];
    std::sort(total.begin(), total.end());
    info("multiplying ops per lane and attempt", fmt("%.0f..%.0f of %u, mean %.1f", total.front(), total.back(),
                                                      rounds * TENQ_TEMPLATE_OPS, mf + ms));

    std::vector<double> us(600);
    for (size_t n = 0; n < us.size(); n++) {
        uint8_t v[32];
        const auto t0 = std::chrono::steady_clock::now();
        e.value_at(700000 + n, v);
        us[n] = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    }
    std::sort(us.begin(), us.end());
    info("wall clock of the reference, one thread", fmt("median %.0f us, p1 %.0f, p99 %.0f", us[300], us[6], us[594]));
}

static void differential_and_linear(const Epoch &e) {
    std::printf("\nD. Differential and linear structure\n");
    const int TR = 20000;
    std::vector<unsigned> h(TR, 128);
    AUDIT_PARALLEL
    for (int t = 0; t < TR; t++) {
        Rng rng{0x2545f491u ^ (uint64_t)t * 2654435761u};
        uint8_t a[PRE], b[PRE], va[32], vb[32];
        fixture(a);
        set_nonce(a, 1000000ull + t);
        std::memcpy(b, a, PRE);
        const uint32_t flips = 1 + rng.below(4);
        for (uint32_t d = 0; d < flips; d++) b[TENQ_OFF_NONCE + rng.below(64)] ^= (uint8_t)(1u << rng.below(8));
        if (!std::memcmp(a, b, PRE)) continue;
        e.value(a, va);
        e.value(b, vb);
        h[t] = hamming(va, vb);
    }
    double mean = 0;
    for (unsigned x : h) mean += x;
    const unsigned lo = *std::min_element(h.begin(), h.end()), hi = *std::max_element(h.begin(), h.end());
    check("no low-weight differential found", lo >= 80 && hi <= 176,
          fmt("%d trials of 1 to 4 flipped bits, Hamming in [%u, %u], mean %.2f", TR, lo, hi, mean / TR));

    const int masks = 48, samples = 2000;
    std::vector<uint8_t> in((size_t)masks * 64), out((size_t)masks * 32), agree((size_t)masks * samples);
    for (int m = 0; m < masks; m++) {
        Rng rng{0xdeadbeefu ^ (uint64_t)m * 2246822519u};
        for (int i = 0; i < 64; i++) in[(size_t)m * 64 + i] = (uint8_t)rng.next();
        for (int i = 0; i < 32; i++) out[(size_t)m * 32 + i] = (uint8_t)rng.next();
    }
    AUDIT_PARALLEL
    for (int job = 0; job < masks * samples; job++) {
        const uint8_t *im = &in[(size_t)(job / samples) * 64], *om = &out[(size_t)(job / samples) * 32];
        uint8_t p[PRE], v[32];
        fixture(p);
        set_nonce(p, 2000000ull + job % samples);
        for (int i = 0; i < 64; i++) p[TENQ_OFF_NONCE + i] ^= im[i];
        e.value(p, v);
        unsigned parity = 0;
        for (int i = 0; i < 64; i++) parity += popcount(p[TENQ_OFF_NONCE + i] & im[i]);
        for (int i = 0; i < 32; i++) parity += popcount(v[i] & om[i]);
        agree[job] = (parity & 1u) == 0;
    }
    double worst = 0;
    for (int m = 0; m < masks; m++) {
        unsigned n = 0;
        for (int s = 0; s < samples; s++) n += agree[(size_t)m * samples + s];
        worst = std::max(worst, std::fabs((double)n / samples - 0.5));
    }
    const double lbound = 0.5 * 5.0 / std::sqrt((double)samples);
    check("no linear bias over random masks", worst < lbound,
          fmt("max |bias| %.5f over %d masks x %d samples, bound %.5f", worst, masks, samples, lbound));

    const int BS = 6000;
    std::vector<uint8_t> flipped((size_t)BS * 32);
    AUDIT_PARALLEL
    for (int n = 0; n < BS; n++) {
        uint8_t a[PRE], b[PRE], va[32], vb[32];
        fixture(a);
        set_nonce(a, 3000000ull + n);
        std::memcpy(b, a, PRE);
        b[TENQ_OFF_NONCE + 3] ^= 0x10;
        e.value(a, va);
        e.value(b, vb);
        for (int i = 0; i < 32; i++) flipped[(size_t)n * 32 + i] = (uint8_t)(va[i] ^ vb[i]);
    }
    Rng rng{0x1234abcd};
    double corr = 0;
    for (int q = 0; q < 4000; q++) {
        const unsigned i = rng.below(256), j = rng.below(256);
        if (i == j) continue;
        unsigned ni = 0, nj = 0, nij = 0;
        for (int n = 0; n < BS; n++) {
            const unsigned bi = bit(&flipped[(size_t)n * 32], i), bj = bit(&flipped[(size_t)n * 32], j);
            ni += bi;
            nj += bj;
            nij += bi & bj;
        }
        const double pi = (double)ni / BS, pj = (double)nj / BS, den = std::sqrt(pi * (1 - pi) * pj * (1 - pj));
        if (den > 1e-9) corr = std::max(corr, std::fabs(((double)nij / BS - pi * pj) / den));
    }
    const double pbound = 5.0 / std::sqrt((double)BS);
    check("output bit pairs are independent", corr < pbound, fmt("max |corr| %.4f over 4000 pairs, bound %.4f", corr, pbound));
}

struct State {
    uint8_t seed[64];
    uint32_t r[TENQ_LANES * TENQ_REGS];
    uint32_t s[TENQ_SCRATCH_WORDS];
    bool operator==(const State &o) const { return std::memcmp(this, &o, sizeof *this) == 0; }
};

static void value_of(const State &x, uint8_t out[32]) { tenq_audit_finish(PROFILE, x.seed, x.r, x.s, out); }

static bool same_value(const State &x, const uint8_t base[32]) {
    uint8_t v[32];
    value_of(x, v);
    return std::memcmp(v, base, 32) == 0;
}

static void flip_any(State &x, Rng &rng) {
    const uint32_t pos = rng.below(TENQ_SCRATCH_WORDS + TENQ_LANES * TENQ_REGS), b = 1u << rng.below(32);
    if (pos < TENQ_SCRATCH_WORDS)
        x.s[pos] ^= b;
    else
        x.r[pos - TENQ_SCRATCH_WORDS] ^= b;
}

static uint32_t rotl(uint32_t x, uint32_t n) { return n & 31 ? (x << (n & 31)) | (x >> (32 - (n & 31))) : x; }

static void final_binding() {
    std::printf("\nF. Binding of the final hash\n");
    Rng rng{0x5ec0007};
    const int trials = 1000;
    const int ks[] = {1, 2, 4, 16, 64, 256};
    unsigned structured = 0, random_kept = 0, restored = 0, tried = 0;
    std::vector<double> aval;
    for (int t = 0; t < trials; t++) {
        State st;
        for (auto &b : st.seed) b = (uint8_t)rng.next();
        for (auto &w : st.r) w = (uint32_t)rng.next();
        for (auto &w : st.s) w = (uint32_t)rng.next();
        uint8_t base[32];
        value_of(st, base);
        const uint32_t a = rng.below(32), b = (a + 1 + rng.below(31)) % 32, i = rng.below(32), k = rng.below(32), j = i & 15;
        std::vector<State> changed(6, st);
        changed[0].s[a * 32 + i] ^= 1u << k;
        changed[0].s[b * 32 + i] ^= 1u << k;
        changed[1].r[a * 16 + j] ^= 1u << k;
        changed[1].s[a * 32 + j] ^= rotl(1, k + j);
        changed[1].s[a * 32 + j + 16] ^= rotl(1, k + j + 16);
        for (uint32_t w = 0; w < 32; w++) changed[2].s[a * 32 + w] ^= rotl(1, k - 7 * w);
        for (uint32_t w = 0; w < 32; w++) std::swap(changed[3].s[a * 32 + w], changed[3].s[b * 32 + w]);
        for (uint32_t w = 0; w < 16; w++) std::swap(changed[3].r[a * 16 + w], changed[3].r[b * 16 + w]);
        std::swap(changed[4].r[a * 16 + j], changed[4].r[a * 16 + (j + 1 + rng.below(15)) % 16]);
        std::swap(changed[5].s[a * 32 + i], changed[5].s[a * 32 + (i + 1 + rng.below(31)) % 32]);
        State twin = st;
        std::memcpy(&twin.r[b * 16], &twin.r[a * 16], 64);
        std::memcpy(&twin.s[b * 32], &twin.s[a * 32], 128);
        uint8_t twin_base[32];
        value_of(twin, twin_base);
        const uint32_t w = rng.below(48);
        for (uint32_t lane : {a, b}) (w < 32 ? twin.s[lane * 32 + w] : twin.r[lane * 16 + w - 32]) ^= 1u << k;
        for (const State &c : changed) structured += !(c == st) && same_value(c, base);
        uint8_t tv[32];
        value_of(twin, tv);
        structured += std::memcmp(tv, twin_base, 32) == 0;
        for (int flips : ks) {
            State x = st;
            for (int f = 0; f < flips; f++) flip_any(x, rng);
            random_kept += !(x == st) && same_value(x, base);
        }
        State x = st;
        flip_any(x, rng);
        uint8_t v[32];
        value_of(x, v);
        aval.push_back(hamming(v, base));
    }
    for (int round = 0; round < 4; round++) {
        State st;
        for (auto &b : st.seed) b = (uint8_t)rng.next();
        for (auto &w : st.r) w = (uint32_t)rng.next();
        for (auto &w : st.s) w = (uint32_t)rng.next();
        uint8_t base[32];
        value_of(st, base);
        const uint32_t a = rng.below(32), b = (a + 1 + rng.below(31)) % 32;
        State x = st;
        x.s[a * 32 + rng.below(32)] ^= 1u << rng.below(32);
        for (uint32_t word = 0; word < 48; word++)
            for (uint32_t cb = 0; cb < 32; cb++) {
                State y = x;
                (word < 32 ? y.s[b * 32 + word] : y.r[b * 16 + word - 32]) ^= 1u << cb;
                restored += same_value(y, base);
                tried++;
            }
    }
    check("no structured change keeps the value", structured == 0,
          fmt("%u of %d x 7: same bit in two lanes, register with its scratchpad bits, rotation pattern, lanes swapped, "
              "registers swapped, words swapped, twin lanes",
              structured, trials));
    check("random bit flips always change the value", random_kept == 0,
          fmt("%u of %d x 6 states with 1, 2, 4, 16, 64 or 256 flipped bits", random_kept, trials));
    check("no change in another lane undoes a change", restored == 0, fmt("%u of %u single-bit changes", restored, tried));
    double mean = 0, var = 0;
    for (double d : aval) mean += d;
    mean /= aval.size();
    for (double d : aval) var += (d - mean) * (d - mean);
    const double sd = std::sqrt(var / aval.size());
    check("one flipped bit changes half the value", std::fabs(mean - 128) < 5 * 8 / std::sqrt((double)trials) && std::fabs(sd - 8) < 1.2,
          fmt("mean %.2f of 256, sd %.2f (ideal 128 and 8)", mean, sd));
}

int main() {
    const Epoch e;
    std::printf("TenQ structural audit, %s profile: %u rounds\n\n", PROFILE_NAME, e.p.rounds);
    internal_state(e);
    work_per_attempt(e);
    differential_and_linear(e);
    final_binding();
    return result("STRUCTURAL AUDIT");
}
