#include "tenq.h"
#include "tenq_audit.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <utility>
#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif
#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif

static_assert(sizeof(uint32_t) == 4 && sizeof(uint64_t) == 8, "TenQ needs exact-width integers");

namespace {

constexpr uint32_t LANES = TENQ_LANES, REGS = TENQ_REGS, NODE_WORDS = TENQ_NODE_WORDS;
constexpr uint32_t ITEM_NODES = TENQ_ITEM_NODES, ITEM_WORDS = TENQ_ITEM_WORDS, WORDS_PER_LANE = ITEM_WORDS / LANES;
constexpr uint32_t SCRATCH_WORDS = TENQ_SCRATCH_WORDS, SCRATCH_LANE_WORDS = TENQ_SCRATCH_LANE_WORDS;
constexpr uint32_t TEMPLATES = TENQ_TEMPLATES, TEMPLATE_OPS = TENQ_TEMPLATE_OPS;
constexpr uint64_t GOLD = 0x9e3779b97f4a7c15ull;

inline uint32_t rotl32(uint32_t x, uint32_t n) {
    n &= 31u;
    return n ? (x << n) | (x >> (32u - n)) : x;
}
inline uint64_t rotl64(uint64_t x, uint32_t n) {
    n &= 63u;
    return n ? (x << n) | (x >> (64u - n)) : x;
}
inline uint32_t mulhi32(uint32_t a, uint32_t b) { return (uint32_t)(((uint64_t)a * b) >> 32); }
inline uint32_t mix32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}
inline uint64_t splitmix64(uint64_t x) {
    x += GOLD;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
inline uint32_t fold64(uint64_t v) { return (uint32_t)v ^ (uint32_t)(v >> 32); }
inline uint32_t bswap32(uint32_t x) {
    return (x << 24) | ((x & 0xff00u) << 8) | ((x >> 8) & 0xff00u) | (x >> 24);
}
inline uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32); }

inline uint64_t mulhi64(uint64_t a, uint64_t b) {
#if defined(_MSC_VER) && defined(_M_X64)
    return __umulh(a, b);
#elif defined(__SIZEOF_INT128__)
    return (uint64_t)(((unsigned __int128)a * b) >> 64);
#else
    const uint64_t a0 = (uint32_t)a, a1 = a >> 32, b0 = (uint32_t)b, b1 = b >> 32;
    const uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
    return p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
#endif
}

void keccakf(uint64_t a[25]) {
    static const uint64_t RC[24] = {0x1ull, 0x8082ull, 0x800000000000808aull, 0x8000000080008000ull, 0x808bull,
                                    0x80000001ull, 0x8000000080008081ull, 0x8000000000008009ull, 0x8aull, 0x88ull,
                                    0x80008009ull, 0x8000000aull, 0x8000808bull, 0x800000000000008bull,
                                    0x8000000000008089ull, 0x8000000000008003ull, 0x8000000000008002ull,
                                    0x8000000000000080ull, 0x800aull, 0x800000008000000aull, 0x8000000080008081ull,
                                    0x8000000000008080ull, 0x80000001ull, 0x8000000080008008ull};
    // rho offsets along the pi walk that starts at lane 1
    static const uint32_t RHO[24] = {1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44};
    static const int PI[24] = {10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1};
    for (int rd = 0; rd < 24; rd++) {
        uint64_t c[5];
        for (int x = 0; x < 5; x++) c[x] = a[x] ^ a[x + 5] ^ a[x + 10] ^ a[x + 15] ^ a[x + 20];
        for (int x = 0; x < 5; x++) {
            const uint64_t d = c[(x + 4) % 5] ^ rotl64(c[(x + 1) % 5], 1);
            for (int y = 0; y < 5; y++) a[5 * y + x] ^= d;
        }
        uint64_t last = a[1];
        for (int k = 0; k < 24; k++) {
            const uint64_t next = a[PI[k]];
            a[PI[k]] = rotl64(last, RHO[k]);
            last = next;
        }
        for (int y = 0; y < 5; y++) {
            const uint64_t row[5] = {a[5 * y], a[5 * y + 1], a[5 * y + 2], a[5 * y + 3], a[5 * y + 4]};
            for (int x = 0; x < 5; x++) a[5 * y + x] = row[x] ^ (~row[(x + 1) % 5] & row[(x + 2) % 5]);
        }
        a[0] ^= RC[rd];
    }
}

struct Xof {
    uint64_t a[25] = {};
    uint32_t p = 0;
    bool finalized = false;
    uint64_t suffix = 0x1f;

    static Xof shake(const char *tag) {
        Xof s;
        s.absorb((const uint8_t *)tag, std::strlen(tag));
        return s;
    }
    // cSHAKE256 of NIST SP 800-185 with an empty function name and customization `custom`.
    static Xof cshake(const char *custom) {
        Xof x;
        x.suffix = 0x04;
        x.left_encode(136);
        x.left_encode(0);
        const size_t n = std::strlen(custom);
        x.left_encode(8 * (uint64_t)n);
        x.absorb((const uint8_t *)custom, n);
        while (x.p != 0) x.byte(0);
        return x;
    }
    void left_encode(uint64_t v) {
        uint8_t bytes[8];
        for (int i = 0; i < 8; i++) bytes[i] = (uint8_t)(v >> (56 - 8 * i));
        int skip = 0;
        while (skip < 7 && bytes[skip] == 0) skip++;
        byte((uint8_t)(8 - skip));
        absorb(bytes + skip, (size_t)(8 - skip));
    }
    void byte(uint8_t b) {
        a[p >> 3] ^= (uint64_t)b << (8 * (p & 7));
        if (++p == 136) {
            keccakf(a);
            p = 0;
        }
    }
    void absorb(const uint8_t *d, size_t n) {
        for (size_t i = 0; i < n; i++) byte(d[i]);
    }
    void u32v(uint32_t x) {
        const uint8_t b[4] = {(uint8_t)x, (uint8_t)(x >> 8), (uint8_t)(x >> 16), (uint8_t)(x >> 24)};
        absorb(b, 4);
    }
    void words(const uint32_t *w, size_t n) {
        for (size_t i = 0; i < n; i++) u32v(w[i]);
    }
    uint8_t squeeze_byte() {
        if (!finalized) {
            a[p >> 3] ^= suffix << (8 * (p & 7));
            a[16] ^= 0x8000000000000000ull;
            keccakf(a);
            p = 0;
            finalized = true;
        }
        if (p == 136) {
            keccakf(a);
            p = 0;
        }
        const uint8_t b = (uint8_t)(a[p >> 3] >> (8 * (p & 7)));
        p++;
        return b;
    }
    uint32_t squeeze_u32() {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= (uint32_t)squeeze_byte() << (8 * i);
        return v;
    }
    void squeeze(uint8_t *out, size_t n) {
        for (size_t i = 0; i < n; i++) out[i] = squeeze_byte();
    }
};

const Xof &lane_prefix() {
    static const Xof x = Xof::cshake("TENRAI/TENQ/LANE");
    return x;
}
const Xof &final_prefix() {
    static const Xof x = Xof::cshake("TENRAI/TENQ/FINAL");
    return x;
}

void compress32(const uint32_t in[32], uint64_t d0, uint64_t d1, uint32_t out[32]) {
    uint64_t a[25];
    for (int i = 0; i < 16; i++) a[i] = (uint64_t)in[2 * i] | ((uint64_t)in[2 * i + 1] << 32);
    a[16] = d0;
    a[17] = d1;
    for (int i = 18; i < 25; i++) a[i] = GOLD * (uint64_t)(i + 1);
    keccakf(a);
    for (int i = 0; i < 16; i++) {
        out[2 * i] = (uint32_t)a[i];
        out[2 * i + 1] = (uint32_t)(a[i] >> 32);
    }
}

inline uint32_t op(uint32_t code, uint32_t x, uint32_t y, uint32_t z, uint32_t m, uint32_t rot) {
    switch (code) {
    case 0: return x + (y ^ m);
    case 1: return x - (z + m);
    case 2: return x ^ rotl32(y, rot) ^ m;
    case 3: return x * (y | 1u);
    case 4: return rotl32(x + y, z + rot) ^ m;
    case 5: return mix32(x ^ y ^ m) + z;
    case 6: return x + mulhi32(y | 1u, z ^ m);
    case 7: return bswap32(x) + (y ^ m);
    case 8: return x ^ (y < z ? m : ~m);
    case 9: return x + (y >> (z & 31u)) + m;
    case 10: return rotl32(x ^ z, rot) + mix32(y + m);
    case 11: return x + y + z + m;
    case 12: return x ^ ((y < z ? y : z) + m);
    case 13: return (x * (z | 1u)) ^ rotl32(y, rot);
    case 14: return x + ((y > (z ^ m) ? y : (z ^ m)) ^ rotl32(y, rot));
    default: return rotl32(x, rot) ^ (y + z) ^ m;
    }
}

bool profile(uint32_t id, tenq_profile &p) { return tenq_profile_get(id, &p) != 0; }
uint64_t cache_words_of(const tenq_profile &p) { return (1ull << p.cache_log2_bytes) / 4; }
uint64_t dataset_words_of(const tenq_profile &p) { return (1ull << p.dataset_log2_bytes) / 4; }
uint32_t item_mask_of(const tenq_profile &p) { return (uint32_t)((1ull << p.dataset_log2_bytes) / (ITEM_WORDS * 4) - 1); }

// A link packs the next row index and a 3-bit block rotation.
uint32_t node_start(const uint8_t eseed[64], uint32_t index, uint32_t chain, uint32_t acc[32]) {
    const uint64_t sa = le64(eseed), sb = le64(eseed + 8);
    const uint64_t key = chain ? sb : sa;
    const uint32_t salt = chain ? ((uint32_t)sa ^ 0x6a09e667u) : (uint32_t)sb;
    uint64_t x = key ^ ((uint64_t)index * GOLD);
    for (uint32_t w = 0; w < 32; w++) {
        x = splitmix64(x + w);
        acc[w] = fold64(x);
    }
    return mix32(index ^ salt);
}

inline void prefetch_row(const uint32_t *cache, uint32_t row) {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_prefetch((const char *)(cache + (size_t)row * 32), _MM_HINT_T0);
    _mm_prefetch((const char *)(cache + (size_t)row * 32 + 16), _MM_HINT_T0);
#else
    (void)cache;
    (void)row;
#endif
}

// Rotate the row by 16-byte blocks before adding it to the accumulator.
inline uint32_t node_step(uint32_t acc[32], const uint32_t *row, uint32_t t, uint32_t link) {
    const uint32_t rot = 1 + (t * 7u) % 31u;
    const uint32_t shift = link >> 29;
    for (uint32_t v = 0; v < 8; v++) {
        const uint32_t src = 4 * ((v + shift) & 7);
        for (uint32_t i = 0; i < 4; i++) acc[4 * v + i] = rotl32(acc[4 * v + i] + row[src + i], rot);
    }
    return mix32(acc[t & 31] ^ acc[(t * 5 + 3) & 31] ^ (t * 0x85ebca6bu));
}

void node_finish(const uint32_t acc0[32], const uint32_t acc1[32], const uint8_t eseed[64], uint32_t index,
                 uint32_t out[32]) {
    uint32_t both[32];
    for (int w = 0; w < 32; w++) both[w] = acc0[w] ^ rotl32(acc1[w], 16);
    compress32(both, le64(eseed) ^ index, le64(eseed + 8) + index, out);
}

void node(const uint32_t *cache, uint64_t cache_words, const uint8_t eseed[64], uint32_t index, uint32_t reads,
          uint32_t out[32]) {
    const uint32_t mask = (uint32_t)(cache_words / 32 - 1);
    uint32_t acc[2][32];
    for (uint32_t chain = 0; chain < 2; chain++) {
        uint32_t link = node_start(eseed, index, chain, acc[chain]);
        for (uint32_t t = 0; t < reads / 2; t++) link = node_step(acc[chain], cache + (size_t)(link & mask) * 32, t, link);
    }
    node_finish(acc[0], acc[1], eseed, index, out);
}

// Advance all 16 chains together to overlap cache misses.
void item(const uint32_t *cache, uint64_t cache_words, const uint8_t eseed[64], uint32_t index, uint32_t reads,
          uint32_t out[ITEM_WORDS]) {
    const uint32_t mask = (uint32_t)(cache_words / 32 - 1);
    uint32_t acc[ITEM_NODES][2][32];
    uint32_t link[ITEM_NODES][2];
    for (uint32_t k = 0; k < ITEM_NODES; k++)
        for (uint32_t c = 0; c < 2; c++) {
            link[k][c] = node_start(eseed, index * ITEM_NODES + k, c, acc[k][c]);
            prefetch_row(cache, link[k][c] & mask);
        }
    for (uint32_t t = 0; t < reads / 2; t++)
        for (uint32_t k = 0; k < ITEM_NODES; k++)
            for (uint32_t c = 0; c < 2; c++) {
                const uint32_t l = link[k][c];
                link[k][c] = node_step(acc[k][c], cache + (size_t)(l & mask) * 32, t, l);
                prefetch_row(cache, link[k][c] & mask);
            }
    for (uint32_t k = 0; k < ITEM_NODES; k++) node_finish(acc[k][0], acc[k][1], eseed, index * ITEM_NODES + k, out + k * 32);
}

bool cache_fits(const tenq_profile &p, const uint32_t *cache, uint64_t cache_words) {
    return cache && cache_words == cache_words_of(p);
}

#include "tenq_templates.inc"

void make_templates(const uint8_t eseed[64], tenq_ins out[TEMPLATES * TEMPLATE_OPS]) {
    Xof s = Xof::shake("TENRAI/TENQ/TEMPLATES");
    s.absorb(eseed, 64);
    uint8_t first[8];
    s.squeeze(first, 8);
    uint64_t x = le64(first);
    auto rand = [&x]() {
        x += GOLD;
        return splitmix64(x);
    };
    constexpr uint32_t TOTAL = TEMPLATES * TEMPLATE_OPS;
    uint32_t codes[TOTAL];
    for (uint32_t i = 0; i < TOTAL; i++) codes[i] = i * 16 / TOTAL;
    for (uint32_t i = TOTAL - 1; i >= 1; i--) {
        const uint32_t j = (uint32_t)mulhi64(rand(), i + 1);
        std::swap(codes[i], codes[j]);
    }
    repair_template_codes(codes);
    for (uint32_t t = 0; t < TEMPLATES; t++) {
        tenq_ins *tpl = out + t * TEMPLATE_OPS;
        bool accepted = false;
        for (uint32_t attempt = 0; attempt < TEMPLATE_RANDOM_DRAWS; attempt++) {
            uint32_t dsts[12] = {4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
            for (uint32_t i = 11; i >= 1; i--) {
                const uint32_t j = (uint32_t)mulhi64(rand(), i + 1);
                std::swap(dsts[i], dsts[j]);
            }
            for (uint32_t k = 0; k < TEMPLATE_OPS; k++) {
                const uint64_t h = rand();
                const uint32_t dst = dsts[k];
                uint32_t a = (uint32_t)(h & 15);
                while (a == dst) a = (a + 1) & 15;
                uint32_t b = (uint32_t)((h >> 4) & 15);
                while (b == dst || b == a) b = (b + 1) & 15;
                tpl[k] = {codes[t * TEMPLATE_OPS + k], dst, a, b, 1 + (uint32_t)((h >> 8) % 31), (uint32_t)(h >> 32) | 1u};
            }
            if (reads_item(tpl)) {
                accepted = true;
                break;
            }
        }
        if (!accepted) fallback_template(codes + t * TEMPLATE_OPS, tpl);
    }
}

inline uint32_t contrib(const uint32_t r[REGS], uint32_t lane) {
    return mix32(r[12] ^ rotl32(r[13], lane) ^ r[14] ^ ((lane + 1) * 0x9e3779b9u));
}

bool preimage_valid(const uint8_t *pre) {
    return pre && std::memcmp(pre, "TRAI_POW_V1", 11) == 0 && pre[TENQ_OFF_ALGO] == TENQ_ALGORITHM_ID;
}

// The final hash binds all registers and the scratchpad lane digests.
void finish(uint32_t profile_id, const uint8_t seed[64], const uint32_t r[LANES][REGS], const uint32_t *scratch,
            uint8_t value[32]) {
    Xof f = final_prefix();
    f.absorb(seed, 64);
    f.u32v(profile_id);
    for (uint32_t lane = 0; lane < LANES; lane++) f.words(r[lane], REGS);
    for (uint32_t c = 0; c < LANES; c++) {
        Xof z = lane_prefix();
        z.u32v(c);
        z.words(&scratch[c * 32], 32);
        uint8_t digest[32];
        z.squeeze(digest, 32);
        f.absorb(digest, 32);
    }
    f.squeeze(value, 32);
}

#ifdef TENQ_AUDIT
void probe(const uint32_t r[LANES][REGS], const uint32_t *scratch, uint32_t idx, uint32_t out[8]) {
    for (uint32_t i = 0; i < 8; i++) out[i] = 0;
    for (uint32_t l = 0; l < LANES; l++)
        for (uint32_t j = 0; j < REGS; j++) out[(l + j) & 7] ^= rotl32(r[l][j], (l * 3 + j) & 31);
    for (uint32_t i = 0; i < SCRATCH_WORDS; i++) out[i & 7] ^= rotl32(scratch[i], (i >> 3) & 31);
    out[0] ^= idx;
}
#endif

template <class Fetch>
void run(const tenq_profile &p, const uint8_t pre[TENQ_POW_PREIMAGE_BYTES], const uint8_t eseed[64], Fetch fetch,
         uint8_t value[32]) {
    Xof s = Xof::shake("TENRAI/TENQ/ATTEMPT");
    s.absorb(pre, TENQ_POW_PREIMAGE_BYTES);
    uint8_t seed[64];
    s.squeeze(seed, 64);
    tenq_ins tpl[TEMPLATES * TEMPLATE_OPS];
    make_templates(eseed, tpl);
    const uint64_t sa = le64(seed), sb = le64(seed + 8);
    uint32_t sw[16];
    for (int i = 0; i < 16; i++) sw[i] = le32(seed + 4 * i);
    std::vector<uint32_t> scratch(SCRATCH_WORDS);
    for (uint32_t i = 0; i < SCRATCH_WORDS; i++)
        scratch[i] = fold64(splitmix64(sa + (uint64_t)i * GOLD) ^ splitmix64(sb ^ ((uint64_t)i * 0xff51afd7ed558ccdull)));
    uint32_t r[LANES][REGS];
    for (uint32_t lane = 0; lane < LANES; lane++) {
        uint64_t x = sa ^ splitmix64(sb + ((uint64_t)lane << 32));
        for (uint32_t j = 0; j < REGS; j++) {
            x = splitmix64(x + GOLD + j + (uint64_t)lane * 0x100000001b3ull);
            r[lane][j] = mix32(fold64(x) ^ sw[(lane + j) & 15] ^ (lane * 0x85ebca6bu) ^ (j * 0xc2b2ae35u));
        }
    }
    uint32_t prev = 0;
    for (uint32_t lane = 0; lane < LANES; lane++) prev ^= contrib(r[lane], lane);
    const uint32_t mask = item_mask_of(p);
    uint32_t idx = mix32(prev ^ sw[0]) & mask;
    uint32_t data[ITEM_WORDS];
    for (uint32_t t = 0; t < p.rounds; t++) {
        fetch(idx, data);
        const uint32_t pick = (prev >> 20) & (TEMPLATES - 1);
        const tenq_ins *ops = tpl + pick * TEMPLATE_OPS;
#ifdef TENQ_AUDIT
        if (g_tenq_audit.log_len < g_tenq_audit.log_cap) {
            if (g_tenq_audit.index_log) g_tenq_audit.index_log[g_tenq_audit.log_len] = idx;
            if (g_tenq_audit.template_log) g_tenq_audit.template_log[g_tenq_audit.log_len] = pick;
            g_tenq_audit.log_len++;
        }
#endif
        uint32_t sread[LANES];
        for (uint32_t l = 0; l < LANES; l++) {
            const uint32_t *w = data + l * WORDS_PER_LANE;
            for (uint32_t j = 0; j < WORDS_PER_LANE; j++) r[l][j] ^= w[j];
            const uint32_t from = (r[l][8] ^ w[0]) & (SCRATCH_WORDS - 1);
            sread[l] = scratch[from];
#ifdef TENQ_AUDIT
            if (g_tenq_audit.scratch_reads) g_tenq_audit.scratch_reads[from]++;
#endif
        }
        uint32_t con[LANES];
        for (uint32_t l = 0; l < LANES; l++) {
            uint32_t *regs = r[l];
            regs[9] += sread[l];
            const uint32_t salt = (t * 0x9e3779b9u) ^ (l * 0x85ebca6bu);
            for (uint32_t k = 0; k < TEMPLATE_OPS; k++) {
                const tenq_ins &ins = ops[k];
                regs[ins.dst] = op(ins.op, regs[ins.dst], regs[ins.a], regs[ins.b], ins.imm ^ salt, ins.rot);
            }
            const uint32_t to = l * SCRATCH_LANE_WORDS + (regs[10] & (SCRATCH_LANE_WORDS - 1));
#ifdef TENQ_AUDIT
            if (g_tenq_audit.scratch_writes) g_tenq_audit.scratch_writes[to]++;
            if (!g_tenq_audit.disable_scratch_write)
#endif
                scratch[to] ^= regs[11];
            con[l] = contrib(regs, l);
        }
        uint32_t next = 0;
        for (uint32_t l = 0; l < LANES; l++) next ^= con[l];
        const uint32_t o1 = 1 + (next & 15), o2 = 16 + ((next >> 4) & 15);
        for (uint32_t l = 0; l < LANES; l++) r[l][15] = rotl32(r[l][15] ^ con[(l + o1) & 31], 13) + con[(l + o2) & 31];
        idx = mix32(next ^ sw[t & 15] ^ t ^ 0x6a09e667u) & mask;
        prev = next;
#ifdef TENQ_AUDIT
        if (g_tenq_audit.probe_enable && t == g_tenq_audit.probe_round) probe(r, scratch.data(), idx, g_tenq_audit.probe_out);
        if (g_tenq_audit.xor_mask && t == g_tenq_audit.at_round) {
            if (g_tenq_audit.target_scratch)
                scratch[g_tenq_audit.lane % SCRATCH_WORDS] ^= g_tenq_audit.xor_mask;
            else
                r[g_tenq_audit.lane % LANES][g_tenq_audit.reg % REGS] ^= g_tenq_audit.xor_mask;
        }
#endif
    }
    finish(p.id, seed, r, scratch.data(), value);
}

} // namespace

#ifdef TENQ_AUDIT
thread_local tenq_audit_hooks g_tenq_audit = {};

extern "C" void tenq_audit_finish(uint32_t profile_id, const uint8_t seed[64], const uint32_t regs[TENQ_LANES * TENQ_REGS],
                                  const uint32_t scratch[TENQ_SCRATCH_WORDS], uint8_t value[32]) {
    uint32_t r[LANES][REGS];
    std::memcpy(r, regs, sizeof r);
    finish(profile_id, seed, r, scratch, value);
}
#endif

extern "C" int tenq_profile_get(uint32_t id, tenq_profile *out) {
    if (!out) return 0;
    switch (id) {
    case TENQ_PROFILE_TEST: *out = {id, 20u, 1u, 32u, 22u, 64u}; return 1;
    case TENQ_PROFILE_BENCH: *out = {id, 24u, 1u, 32u, 26u, 256u}; return 1;
    case TENQ_PROFILE_PROD2G: *out = {id, 28u, 1u, 352u, 31u, 128u}; return 1;
    default: return 0;
    }
}
extern "C" uint64_t tenq_cache_bytes(uint32_t id) {
    tenq_profile p;
    return profile(id, p) ? 1ull << p.cache_log2_bytes : 0;
}
extern "C" uint64_t tenq_cache_words(uint32_t id) { return tenq_cache_bytes(id) / 4; }
extern "C" uint64_t tenq_dataset_bytes(uint32_t id) {
    tenq_profile p;
    return profile(id, p) ? 1ull << p.dataset_log2_bytes : 0;
}
extern "C" uint64_t tenq_dataset_words(uint32_t id) { return tenq_dataset_bytes(id) / 4; }

extern "C" int tenq_epoch_of_anchor_height_checked(uint64_t anchor_height, uint32_t *out_epoch) {
    const uint64_t epoch = anchor_height / TENQ_EPOCH_HEIGHTS;
    if (!out_epoch || epoch > 0xffffffffull) return 0;
    *out_epoch = (uint32_t)epoch;
    return 1;
}

extern "C" int tenq_epoch_seed(uint32_t profile_id, const uint8_t chain_id[48], uint32_t epoch, uint8_t out[64]) {
    tenq_profile p;
    if (!chain_id || !out || !profile(profile_id, p)) return 0;
    Xof s = Xof::shake("TENRAI/TENQ/EPOCH");
    s.absorb(chain_id, 48);
    s.u32v(profile_id);
    s.u32v(TENQ_SPEC_REVISION);
    s.u32v(epoch);
    s.squeeze(out, 64);
    return 1;
}

// Row i-1 selects the two earlier rows mixed into row i.
extern "C" int tenq_cache_make(uint32_t profile_id, const uint8_t chain_id[48], uint32_t epoch, uint32_t *cache,
                               uint64_t cache_words) {
    tenq_profile p;
    uint8_t eseed[64];
    if (!profile(profile_id, p) || !cache_fits(p, cache, cache_words) || !tenq_epoch_seed(profile_id, chain_id, epoch, eseed))
        return 0;
    const uint64_t rows = cache_words / 32;
    Xof s = Xof::shake("TENRAI/TENQ/CACHE");
    s.absorb(eseed, 64);
    s.u32v(profile_id);
    for (uint32_t w = 0; w < 32; w++) cache[w] = s.squeeze_u32();
    for (uint32_t pass = 0; pass < p.cache_mix_passes; pass++) {
        for (uint64_t i = pass == 0 ? 1 : 0; i < rows; i++) {
            const uint64_t prev = i == 0 ? rows - 1 : i - 1;
            const uint64_t span = pass == 0 ? i : rows;
            const uint64_t j1 = ((uint64_t)cache[prev * 32] * span) >> 32;
            const uint64_t j2 = ((uint64_t)cache[prev * 32 + 1] * span) >> 32;
            const uint32_t salt = ((uint32_t)i * 0x85ebca6bu) ^ (pass * 0x9e3779b9u);
            for (uint32_t w = 0; w < 32; w++) {
                const uint32_t a = cache[prev * 32 + w], b = cache[j1 * 32 + w], d = cache[j2 * 32 + ((w + 13) & 31)];
                const uint32_t old = pass == 0 ? 0 : cache[i * 32 + w];
                cache[i * 32 + w] = (mix32((a + b) ^ salt ^ w) ^ rotl32(d, w)) ^ old;
            }
        }
    }
    return 1;
}

extern "C" int tenq_dataset_node_checked(uint32_t profile_id, const uint32_t *cache, uint64_t cache_words,
                                         const uint8_t epoch_seed[64], uint32_t index, uint32_t out[32]) {
    tenq_profile p;
    if (!profile(profile_id, p) || !cache_fits(p, cache, cache_words) || !epoch_seed || !out ||
        index >= dataset_words_of(p) / NODE_WORDS)
        return 0;
    node(cache, cache_words, epoch_seed, index, p.node_reads, out);
    return 1;
}

extern "C" int tenq_dataset_item_checked(uint32_t profile_id, const uint32_t *cache, uint64_t cache_words,
                                         const uint8_t epoch_seed[64], uint32_t index, uint32_t out[256]) {
    tenq_profile p;
    if (!profile(profile_id, p) || !cache_fits(p, cache, cache_words) || !epoch_seed || !out ||
        index > item_mask_of(p))
        return 0;
    item(cache, cache_words, epoch_seed, index, p.node_reads, out);
    return 1;
}

extern "C" int tenq_dataset_make(uint32_t profile_id, const uint32_t *cache, uint64_t cache_words,
                                 const uint8_t epoch_seed[64], uint32_t *dataset, uint64_t dataset_words) {
    tenq_profile p;
    if (!profile(profile_id, p) || !cache_fits(p, cache, cache_words) || !epoch_seed || !dataset ||
        dataset_words != dataset_words_of(p))
        return 0;
    const int64_t items = (int64_t)(dataset_words / ITEM_WORDS);
#ifdef _OPENMP
#pragma omp parallel for schedule(static)
#endif
    for (int64_t i = 0; i < items; i++)
        item(cache, cache_words, epoch_seed, (uint32_t)i, p.node_reads, dataset + (uint64_t)i * ITEM_WORDS);
    return 1;
}

extern "C" void tenq_words_digest(const uint32_t *words, uint64_t count, uint8_t out[32]) {
    Xof s = Xof::shake("TENRAI/TENQ/DIGEST");
    s.words(words, (size_t)count);
    s.squeeze(out, 32);
}

extern "C" int tenq_evaluate(uint32_t profile_id, const uint8_t pre[TENQ_POW_PREIMAGE_BYTES],
                             const uint8_t epoch_seed[64], const uint32_t *dataset, uint64_t dataset_words,
                             uint8_t value[TENQ_WORK_VALUE_BYTES]) {
    tenq_profile p;
    if (!profile(profile_id, p) || !preimage_valid(pre) || !epoch_seed || !dataset || !value ||
        dataset_words != dataset_words_of(p))
        return 0;
    run(p, pre, epoch_seed, [&](uint32_t index, uint32_t *out) {
        std::memcpy(out, dataset + (uint64_t)index * ITEM_WORDS, ITEM_WORDS * 4);
    }, value);
    return 1;
}

extern "C" int tenq_evaluate_light(uint32_t profile_id, const uint8_t pre[TENQ_POW_PREIMAGE_BYTES],
                                   const uint8_t epoch_seed[64], const uint32_t *cache, uint64_t cache_words,
                                   uint8_t value[TENQ_WORK_VALUE_BYTES]) {
    tenq_profile p;
    if (!profile(profile_id, p) || !preimage_valid(pre) || !epoch_seed || !cache_fits(p, cache, cache_words) || !value)
        return 0;
    run(p, pre, epoch_seed, [&](uint32_t index, uint32_t *out) {
        item(cache, cache_words, epoch_seed, index, p.node_reads, out);
    }, value);
    return 1;
}

extern "C" int tenq_meets_target(const uint8_t work_value[32], const uint8_t target[32]) {
    return work_value && target && std::memcmp(work_value, target, 32) <= 0;
}

extern "C" int tenq_verify(uint32_t profile_id, const uint8_t pre[TENQ_POW_PREIMAGE_BYTES], const uint8_t target[32],
                           const uint8_t epoch_seed[64], const uint32_t *dataset, uint64_t dataset_words,
                           uint8_t work_value_out[32]) {
    uint8_t value[32];
    if (!target || !tenq_evaluate(profile_id, pre, epoch_seed, dataset, dataset_words, value)) return 0;
    if (work_value_out) std::memcpy(work_value_out, value, 32);
    return tenq_meets_target(value, target);
}

extern "C" int tenq_verify_light(uint32_t profile_id, const uint8_t pre[TENQ_POW_PREIMAGE_BYTES],
                                 const uint8_t target[32], const uint8_t epoch_seed[64], const uint32_t *cache,
                                 uint64_t cache_words, uint8_t work_value_out[32]) {
    uint8_t value[32];
    if (!target || !tenq_evaluate_light(profile_id, pre, epoch_seed, cache, cache_words, value)) return 0;
    if (work_value_out) std::memcpy(work_value_out, value, 32);
    return tenq_meets_target(value, target);
}

extern "C" int tenq_mine_cpu(uint32_t profile_id, const uint8_t base[TENQ_POW_PREIMAGE_BYTES], uint64_t start,
                             uint64_t attempts, const uint8_t target[32], const uint8_t epoch_seed[64],
                             const uint32_t *dataset, uint64_t dataset_words, uint64_t *winning_counter,
                             uint8_t winning_value[32]) {
    if (!base || !target || !winning_counter || !winning_value || attempts == 0 || start + (attempts - 1) < start)
        return 0;
    uint8_t pre[TENQ_POW_PREIMAGE_BYTES];
    std::memcpy(pre, base, sizeof pre);
    for (uint64_t n = 0; n < attempts; n++) {
        const uint64_t counter = start + n;
        for (int i = 0; i < 8; i++) pre[TENQ_OFF_NONCE + i] = (uint8_t)(counter >> (8 * i));
        uint8_t value[32];
        if (!tenq_evaluate(profile_id, pre, epoch_seed, dataset, dataset_words, value)) return 0;
        if (tenq_meets_target(value, target)) {
            *winning_counter = counter;
            std::memcpy(winning_value, value, 32);
            return 1;
        }
    }
    return 0;
}

extern "C" void tenq_cshake_prefix_states(uint64_t out[50]) {
    std::memcpy(out, Xof::cshake("TENRAI/TENQ/LANE").a, 200);
    std::memcpy(out + 25, Xof::cshake("TENRAI/TENQ/FINAL").a, 200);
}

extern "C" void tenq_attempt_midstate(const uint8_t pre[TENQ_POW_PREIMAGE_BYTES], uint64_t mid[25], uint64_t last[17]) {
    uint8_t stream[342];
    std::memcpy(stream, "TENRAI/TENQ/ATTEMPT", 19);
    std::memcpy(stream + 19, pre, TENQ_POW_PREIMAGE_BYTES);
    std::memset(mid, 0, 25 * 8);
    for (int b = 0; b < 2; b++) {
        for (int i = 0; i < 136; i++) mid[i >> 3] ^= (uint64_t)stream[b * 136 + i] << (8 * (i & 7));
        keccakf(mid);
    }
    std::memset(last, 0, 17 * 8);
    for (int i = 0; i < 70; i++) last[i >> 3] ^= (uint64_t)stream[272 + i] << (8 * (i & 7));
    last[70 >> 3] ^= 0x1full << (8 * (70 & 7));
    last[16] ^= 0x8000000000000000ull;
}

extern "C" void tenq_templates(const uint8_t epoch_seed[64], tenq_ins out[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS]) {
    make_templates(epoch_seed, out);
}

extern "C" size_t tenq_templates_c(const uint8_t epoch_seed[64], char *out, size_t capacity) {
    tenq_ins tpl[TEMPLATES * TEMPLATE_OPS];
    make_templates(epoch_seed, tpl);
    std::string text = "#define TENQ_TEMPLATES(R, SALT, TPL) \\\n    switch (TPL) { \\\n";
    char line[128];
    for (uint32_t t = 0; t < TEMPLATES; t++) {
        std::snprintf(line, sizeof line, "    case %u: \\\n", t);
        text += line;
        for (uint32_t k = 0; k < TEMPLATE_OPS; k++) {
            const tenq_ins &i = tpl[t * TEMPLATE_OPS + k];
            std::snprintf(line, sizeof line, "        R[%u] = tenq_op_%u(R[%u], R[%u], R[%u], 0x%08xu ^ (SALT), %uu); \\\n",
                          i.dst, i.op, i.dst, i.a, i.b, i.imm, i.rot);
            text += line;
        }
        text += "        break; \\\n";
    }
    text += "    }\n";
    if (out && capacity > text.size()) std::memcpy(out, text.c_str(), text.size() + 1);
    return text.size();
}
