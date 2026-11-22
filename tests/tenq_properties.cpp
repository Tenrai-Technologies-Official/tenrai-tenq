#include "tenq.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#include <utility>

static int failures = 0;

static void check(bool ok, const char *what) {
    if (!ok) {
        std::printf("  FAIL %s\n", what);
        failures++;
    }
}

static void preimage(uint8_t p[TENQ_POW_PREIMAGE_BYTES], uint8_t fill) {
    std::memset(p, fill, TENQ_POW_PREIMAGE_BYTES);
    std::memcpy(p, "TRAI_POW_V1", 11);
    std::memset(p + TENQ_OFF_CHAIN, 0x21, 48);
    p[TENQ_OFF_ALGO] = (uint8_t)TENQ_ALGORITHM_ID;
}

struct Epoch {
    uint8_t seed[64];
    std::vector<uint32_t> cache, data;
    explicit Epoch(uint32_t epoch) : cache(tenq_cache_words(TENQ_PROFILE_TEST)), data(tenq_dataset_words(TENQ_PROFILE_TEST)) {
        uint8_t chain[48];
        std::memset(chain, 0x21, 48);
        tenq_epoch_seed(TENQ_PROFILE_TEST, chain, epoch, seed);
        tenq_cache_make(TENQ_PROFILE_TEST, chain, epoch, cache.data(), cache.size());
        tenq_dataset_make(TENQ_PROFILE_TEST, cache.data(), cache.size(), seed, data.data(), data.size());
    }
};

static void light_equals_full() {
    std::set<std::string> seen;
    for (uint32_t number : {0u, 1u, 41u}) {
        Epoch e(number);
        for (int fill = 0; fill < 32; fill++) {
            uint8_t pre[TENQ_POW_PREIMAGE_BYTES], full[32], light[32];
            preimage(pre, (uint8_t)(fill * 37));
            check(tenq_evaluate(TENQ_PROFILE_TEST, pre, e.seed, e.data.data(), e.data.size(), full) == 1, "full");
            check(tenq_evaluate_light(TENQ_PROFILE_TEST, pre, e.seed, e.cache.data(), e.cache.size(), light) == 1, "light");
            check(std::memcmp(full, light, 32) == 0, "full equals light");
            seen.insert(std::string((const char *)full, 32));
        }
    }
    check(seen.size() == 96, "every preimage and epoch has its own value");
}

static void items_equal_nodes() {
    Epoch e(7);
    for (uint32_t item : {0u, 9u, 4095u}) {
        uint32_t whole[TENQ_ITEM_WORDS], node[32];
        check(tenq_dataset_item_checked(TENQ_PROFILE_TEST, e.cache.data(), e.cache.size(), e.seed, item, whole) == 1, "item");
        check(std::memcmp(whole, e.data.data() + (size_t)item * TENQ_ITEM_WORDS, sizeof whole) == 0, "item in the dataset");
        for (uint32_t k = 0; k < TENQ_ITEM_NODES; k++) {
            check(tenq_dataset_node_checked(TENQ_PROFILE_TEST, e.cache.data(), e.cache.size(), e.seed, item * 8 + k, node) == 1, "node");
            check(std::memcmp(node, whole + k * 32, sizeof node) == 0, "the item's node");
        }
    }
}

static void invalid_inputs_are_refused() {
    Epoch e(7);
    uint8_t pre[TENQ_POW_PREIMAGE_BYTES], value[32];
    uint32_t node[32];
    preimage(pre, 0);
    check(tenq_evaluate(0x54454E7Fu, pre, e.seed, e.data.data(), e.data.size(), value) == 0, "unknown profile");
    check(tenq_evaluate(TENQ_PROFILE_TEST, pre, e.seed, e.data.data(), e.data.size() - 1, value) == 0, "short dataset");
    check(tenq_evaluate_light(TENQ_PROFILE_TEST, pre, e.seed, e.cache.data(), e.cache.size() - 32, value) == 0, "short cache");
    check(tenq_evaluate_light(TENQ_PROFILE_PROD2G, pre, e.seed, e.cache.data(), e.cache.size(), value) == 0, "cache of another profile");
    pre[TENQ_OFF_ALGO] = 0x02;
    check(tenq_evaluate(TENQ_PROFILE_TEST, pre, e.seed, e.data.data(), e.data.size(), value) == 0, "another algorithm");
    preimage(pre, 0);
    pre[3] ^= 1;
    check(tenq_evaluate(TENQ_PROFILE_TEST, pre, e.seed, e.data.data(), e.data.size(), value) == 0, "another prefix");
    const uint32_t nodes = (uint32_t)(e.data.size() / 32);
    check(tenq_dataset_node_checked(TENQ_PROFILE_TEST, e.cache.data(), e.cache.size(), e.seed, nodes, node) == 0, "node past the end");
    check(tenq_dataset_node_checked(TENQ_PROFILE_TEST, e.cache.data(), e.cache.size(), e.seed, nodes - 1, node) == 1, "last node");
    uint32_t epoch = 0;
    check(tenq_epoch_of_anchor_height_checked(34559, &epoch) == 1 && epoch == 0, "epoch 0 ends at 34559");
    check(tenq_epoch_of_anchor_height_checked(34560, &epoch) == 1 && epoch == 1, "epoch 1 starts at 34560");
    check(tenq_epoch_of_anchor_height_checked(~0ull, &epoch) == 0, "epoch out of range");
}

static void the_target_compare_is_inclusive_and_big_endian() {
    uint8_t v[32] = {}, t[32];
    v[0] = 0x12;
    v[31] = 0x40;
    check(tenq_meets_target(v, v) == 1, "equal meets");
    std::memcpy(t, v, 32);
    t[31] = 0x3f;
    check(tenq_meets_target(v, t) == 0, "one above misses");
    t[0] = 0x13;
    check(tenq_meets_target(v, t) == 1, "the first byte weighs most");
}

namespace template_private {
constexpr uint32_t REGS = TENQ_REGS, TEMPLATES = TENQ_TEMPLATES, TEMPLATE_OPS = TENQ_TEMPLATE_OPS;
#include "../src/tenq_templates.inc"
}

// Check word dependencies with a separate Boolean model.
static bool next_address_reads_item(const tenq_ins *tpl) {
    constexpr uint32_t reads[16] = {3, 5, 3, 3, 7, 7, 7, 3, 7, 7, 7, 7, 7, 7, 7, 7};
    constexpr uint32_t invertible[16] = {3, 5, 3, 1, 3, 7, 1, 3, 1, 1, 7, 7, 1, 3, 1, 7};
    bool deps[16][8] = {}, bij[16][8] = {};
    for (uint32_t word = 0; word < 8; word++) deps[word][word] = bij[word][word] = true;
    deps[9][0] = true;
    for (uint32_t k = 0; k < TENQ_TEMPLATE_OPS; k++) {
        const tenq_ins &ins = tpl[k];
        if (ins.op >= 16 || ins.dst >= 16 || ins.a >= 16 || ins.b >= 16) return false;
        const uint32_t operands[3] = {ins.dst, ins.a, ins.b};
        bool next_deps[8] = {}, next_bij[8] = {};
        for (uint32_t word = 0; word < 8; word++) {
            uint32_t paths = 0;
            bool sole_bijective = false;
            for (uint32_t operand = 0; operand < 3; operand++) {
                if ((reads[ins.op] & (1u << operand)) && deps[operands[operand]][word]) {
                    paths++;
                    sole_bijective = bij[operands[operand]][word] && (invertible[ins.op] & (1u << operand));
                }
            }
            next_deps[word] = paths > 0;
            next_bij[word] = paths == 1 && sole_bijective;
        }
        for (uint32_t word = 0; word < 8; word++) {
            deps[ins.dst][word] = next_deps[word];
            bij[ins.dst][word] = next_bij[word];
        }
    }
    for (uint32_t word = 0; word < 8; word++) {
        uint32_t paths = 0;
        bool sole_bijective = false;
        for (uint32_t reg = 12; reg <= 14; reg++) {
            if (deps[reg][word]) {
                paths++;
                sole_bijective = bij[reg][word];
            }
        }
        if (paths == 1 && sole_bijective) return true;
    }
    return false;
}

static void unused_operands_do_not_admit_a_template() {
    // Raw revision-7 Mainnet epoch-24 seed; this remains a generator input at every revision.
    const uint8_t seed[64] = {
        0x31, 0x5c, 0x1a, 0x78, 0x24, 0xf9, 0x50, 0x79, 0xc5, 0x60, 0xdc, 0x21, 0x30, 0x18, 0x10, 0x46,
        0x60, 0xe6, 0x2d, 0x11, 0x72, 0x64, 0x7a, 0xe7, 0x3b, 0x81, 0xc0, 0x4c, 0xaf, 0xe4, 0x6c, 0xcd,
        0x42, 0x44, 0xae, 0xe9, 0xfc, 0x9d, 0x82, 0x0a, 0x3a, 0x60, 0xc4, 0xd5, 0x72, 0x7f, 0x0a, 0x2c,
        0xe8, 0x27, 0xb9, 0xa4, 0x9a, 0x68, 0x04, 0x58, 0x7f, 0x10, 0xb0, 0x00, 0x3f, 0x6f, 0x75, 0x89};
    const tenq_ins rejected[TENQ_TEMPLATE_OPS] = {
        {7u, 11u, 12u, 0u, 17u, 0xbf79d791u},
        {12u, 4u, 1u, 11u, 29u, 0x9875a0f7u},
        {10u, 7u, 5u, 6u, 15u, 0x305f0addu},
        {9u, 5u, 6u, 9u, 17u, 0x0bb34d3bu},
        {7u, 12u, 8u, 4u, 17u, 0xfdd4a043u},
        {0u, 8u, 10u, 11u, 13u, 0x2e8e4245u},
        {12u, 14u, 12u, 13u, 16u, 0xf1b371c9u},
        {4u, 13u, 10u, 14u, 10u, 0xbdf8a6a1u},
        {6u, 9u, 10u, 13u, 11u, 0x9ec76a6du},
        {4u, 6u, 7u, 0u, 25u, 0xba04e5edu},
        {7u, 15u, 4u, 2u, 27u, 0xb80ce807u},
        {5u, 10u, 12u, 13u, 8u, 0x868caf37u}};
    check(!next_address_reads_item(rejected), "unused fields do not create item dependencies");
    tenq_ins generated[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS];
    tenq_templates(seed, generated);
    bool changed = false;
    for (uint32_t k = 0; k < TENQ_TEMPLATE_OPS; k++) {
        const tenq_ins &a = generated[4 * TENQ_TEMPLATE_OPS + k], &b = rejected[k];
        changed |= a.op != b.op || a.dst != b.dst || a.a != b.a || a.b != b.b || a.rot != b.rot || a.imm != b.imm;
    }
    check(changed, "the generator redraws the revision-7 false positive");
    for (uint32_t t = 0; t < TENQ_TEMPLATES; t++)
        check(next_address_reads_item(generated + t * TENQ_TEMPLATE_OPS), "every raw-seed template reads the item");
    uint8_t chain[48];
    std::memset(chain, 0x21, sizeof chain);
    for (uint32_t epoch = 0; epoch < 256; epoch++) {
        uint8_t epoch_seed[64];
        check(tenq_epoch_seed(TENQ_PROFILE_PROD2G, chain, epoch, epoch_seed) == 1, "epoch seed for template screen");
        tenq_templates(epoch_seed, generated);
        for (uint32_t t = 0; t < TENQ_TEMPLATES; t++)
            check(next_address_reads_item(generated + t * TENQ_TEMPLATE_OPS), "generated template passes opcode-aware screen");
    }
}

static void cancelled_item_words_do_not_admit_a_template() {
    // Revision 8 regression fixture for the template dependency check.
    const uint8_t seed[64] = {
        0x5f, 0x89, 0xf8, 0xea, 0x65, 0xb8, 0x11, 0xbf, 0xc2, 0xcc, 0xdb, 0x66, 0x3f, 0xfb, 0x72, 0x21,
        0x33, 0xac, 0x46, 0x9e, 0xe4, 0x6d, 0xb3, 0xb2, 0xe5, 0xa2, 0xf8, 0xb6, 0x04, 0x7e, 0x97, 0xa4,
        0xed, 0x11, 0x94, 0x38, 0xd0, 0xc7, 0x26, 0xbd, 0x45, 0x53, 0x89, 0x3b, 0x46, 0x70, 0xd9, 0xb7,
        0x31, 0x09, 0x73, 0x39, 0xe7, 0xf3, 0x66, 0x2f, 0xa2, 0xfe, 0xc8, 0x64, 0xa6, 0x12, 0xd8, 0x8e,
    };
    const tenq_ins rejected[TENQ_TEMPLATE_OPS] = {
        {7u, 8u, 2u, 14u, 26u, 0x1ceeb1cbu},
        {0u, 12u, 10u, 1u, 25u, 0x1dbd083fu},
        {5u, 11u, 5u, 10u, 22u, 0x59a77f63u},
        {3u, 6u, 1u, 13u, 7u, 0x4b54f51du},
        {6u, 9u, 15u, 0u, 29u, 0x1d2fb093u},
        {11u, 7u, 9u, 15u, 4u, 0xb1dccc07u},
        {10u, 15u, 11u, 2u, 1u, 0xd9edd337u},
        {6u, 4u, 14u, 6u, 17u, 0x1076659bu},
        {8u, 14u, 0u, 1u, 6u, 0xf1354e15u},
        {2u, 13u, 14u, 6u, 25u, 0x61665013u},
        {10u, 10u, 11u, 3u, 15u, 0x2fb67b3fu},
        {12u, 5u, 3u, 6u, 4u, 0x272abd97u},
    };
    check(!next_address_reads_item(rejected), "Boolean oracle rejects the XOR cancellation witness");
    check(!template_private::reads_item(rejected), "production gate rejects the XOR cancellation witness");
    tenq_ins generated[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS];
    tenq_templates(seed, generated);
    for (uint32_t t = 0; t < TENQ_TEMPLATES; t++)
        check(next_address_reads_item(generated + t * TENQ_TEMPLATE_OPS), "generated template has a unique bijective item word");
}

static void repair_preserves_opcode_counts_and_uses_the_first_donor() {
    check(template_private::TEMPLATE_RANDOM_DRAWS == 64, "random template draw cap is fixed");
    uint32_t codes[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS], expected[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS];
    for (uint32_t i = 0; i < TENQ_TEMPLATES * TENQ_TEMPLATE_OPS; i++) codes[i] = expected[i] = i / TENQ_TEMPLATE_OPS;
    const uint32_t recipients[6] = {3, 6, 8, 9, 12, 14};
    for (uint32_t donor = 0; donor < 6; donor++) std::swap(expected[recipients[donor] * TENQ_TEMPLATE_OPS], expected[donor]);
    template_private::repair_template_codes(codes);
    uint32_t totals[16] = {};
    for (uint32_t i = 0; i < TENQ_TEMPLATES * TENQ_TEMPLATE_OPS; i++) {
        check(codes[i] == expected[i], "repair swaps with the deterministic first donor");
        totals[codes[i]]++;
    }
    for (uint32_t op = 0; op < 16; op++) check(totals[op] == 12, "repair preserves global opcode counts");
    for (uint32_t t = 0; t < TENQ_TEMPLATES; t++) {
        bool source = false;
        for (uint32_t k = 0; k < TENQ_TEMPLATE_OPS; k++) source |= template_private::source_bijective(codes[t * TENQ_TEMPLATE_OPS + k]);
        check(source, "each repaired template has a source-bijective instruction");
    }
}

static void fallback_guarantees_the_unique_word_for_every_source_opcode_and_position() {
    const uint32_t source_ops[10] = {0, 1, 2, 4, 5, 7, 10, 11, 13, 15};
    for (uint32_t opcode : source_ops) for (uint32_t position = 0; position < TENQ_TEMPLATE_OPS; position++) {
        uint32_t codes[TENQ_TEMPLATE_OPS];
        for (uint32_t k = 0; k < TENQ_TEMPLATE_OPS; k++) codes[k] = 3;
        codes[position] = opcode;
        tenq_ins tpl[TENQ_TEMPLATE_OPS];
        template_private::fallback_template(codes, tpl);
        bool written[16] = {};
        for (uint32_t k = 0; k < TENQ_TEMPLATE_OPS; k++) {
            check(tpl[k].op == codes[k], "fallback leaves opcode slots unchanged");
            check(tpl[k].dst != tpl[k].a && tpl[k].dst != tpl[k].b && tpl[k].a != tpl[k].b, "fallback operands are distinct");
            check(tpl[k].rot == 1 && tpl[k].imm == 1, "fallback constants are fixed");
            check(!written[tpl[k].dst], "fallback writes each destination once");
            written[tpl[k].dst] = true;
        }
        check(tpl[position].dst == 12, "fallback injects word2 into r12");
        for (uint32_t reg = 4; reg < 16; reg++) check(written[reg], "fallback covers r4 through r15");
        check(next_address_reads_item(tpl), "Boolean oracle proves every fallback form");
        check(template_private::reads_item(tpl), "production gate proves every fallback form");
    }
}

static void templates_keep_exact_counts_and_distinct_registers() {
    Epoch e(7);
    tenq_ins tpl[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS];
    tenq_templates(e.seed, tpl);
    uint32_t counts[16] = {};
    for (uint32_t t = 0; t < TENQ_TEMPLATES; t++) {
        bool written[16] = {};
        for (uint32_t k = 0; k < TENQ_TEMPLATE_OPS; k++) {
            const tenq_ins &i = tpl[t * TENQ_TEMPLATE_OPS + k];
            counts[i.op]++;
            check(i.dst != i.a && i.dst != i.b && i.a != i.b, "distinct registers");
            check(i.rot >= 1 && i.rot <= 31 && (i.imm & 1), "rotation and odd immediate");
            written[i.dst] = true;
        }
        for (uint32_t j = 4; j < 16; j++) check(written[j], "every template writes r4..r15");
        check(next_address_reads_item(tpl + t * TENQ_TEMPLATE_OPS), "the address registers structurally read the item");
    }
    for (uint32_t c = 0; c < 16; c++) check(counts[c] == TENQ_TEMPLATES * TENQ_TEMPLATE_OPS / 16, "exact opcode counts");
    std::vector<char> text(tenq_templates_c(e.seed, nullptr, 0) + 1);
    tenq_templates_c(e.seed, text.data(), text.size());
    char line[96];
    std::snprintf(line, sizeof line, "R[%u] = tenq_op_%u(R[%u], R[%u], R[%u], 0x%08xu ^ (SALT), %uu);", tpl[0].dst, tpl[0].op,
                  tpl[0].dst, tpl[0].a, tpl[0].b, tpl[0].imm, tpl[0].rot);
    check(std::strstr(text.data(), line) != nullptr, "the kernel text carries the templates");
}

static void epochs_rotate_tables_and_values() {
    Epoch a(7), b(8);
    tenq_ins ta[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS], tb[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS];
    tenq_templates(a.seed, ta);
    tenq_templates(b.seed, tb);
    check(std::memcmp(ta, tb, sizeof ta) != 0, "templates change");
    check(a.cache != b.cache && a.data != b.data, "tables change");
    uint8_t pre[TENQ_POW_PREIMAGE_BYTES], va[32], vb[32];
    preimage(pre, 0x5a);
    tenq_evaluate(TENQ_PROFILE_TEST, pre, a.seed, a.data.data(), a.data.size(), va);
    tenq_evaluate(TENQ_PROFILE_TEST, pre, b.seed, b.data.data(), b.data.size(), vb);
    check(std::memcmp(va, vb, 32) != 0, "values change");
}

static void mining_finds_the_first_counter_under_the_target() {
    Epoch e(0);
    uint8_t pre[TENQ_POW_PREIMAGE_BYTES], target[32], value[32];
    preimage(pre, 0);
    std::memset(target, 0xff, 32);
    target[0] = 0x0f;
    uint64_t counter = 0;
    check(tenq_mine_cpu(TENQ_PROFILE_TEST, pre, 100, 4096, target, e.seed, e.data.data(), e.data.size(), &counter, value) == 1, "a find");
    for (uint64_t c = 100; c < counter; c++) {
        for (int i = 0; i < 8; i++) pre[TENQ_OFF_NONCE + i] = (uint8_t)(c >> (8 * i));
        uint8_t v[32];
        tenq_evaluate(TENQ_PROFILE_TEST, pre, e.seed, e.data.data(), e.data.size(), v);
        check(!tenq_meets_target(v, target), "no earlier find");
    }
    check(tenq_meets_target(value, target) == 1, "the find meets the target");
}

static void counter_ranges_and_lengths_are_checked() {
    Epoch e(7);
    uint8_t pre[TENQ_POW_PREIMAGE_BYTES], target[32], value[32], out[32];
    preimage(pre, 0);
    std::memset(target, 0xff, 32);
    uint64_t counter = 0;
    const uint32_t *data = e.data.data();
    const uint64_t words = e.data.size();
    check(tenq_mine_cpu(TENQ_PROFILE_TEST, pre, ~0ull, 2, target, e.seed, data, words, &counter, value) == 0, "a range past 2^64");
    check(tenq_mine_cpu(TENQ_PROFILE_TEST, pre, 5, 0, target, e.seed, data, words, &counter, value) == 0, "no attempts");
    check(tenq_mine_cpu(TENQ_PROFILE_TEST, pre, ~0ull, 1, target, e.seed, data, words, &counter, value) == 1 && counter == ~0ull,
          "the last counter");
    uint32_t node[32];
    for (auto &w : node) w = 0xa5a5a5a5u;
    check(tenq_dataset_node_checked(TENQ_PROFILE_TEST, e.cache.data(), 0, e.seed, 0, node) == 0 && node[0] == 0xa5a5a5a5u,
          "an empty cache is refused and the output left alone");
    tenq_evaluate(TENQ_PROFILE_TEST, pre, e.seed, data, words, value);
    check(tenq_verify(TENQ_PROFILE_TEST, pre, value, e.seed, data, words, out) == 1 && std::memcmp(out, value, 32) == 0,
          "a value meets itself as the target");
    check(tenq_verify_light(TENQ_PROFILE_TEST, pre, value, e.seed, e.cache.data(), e.cache.size(), out) == 1, "light verification");
}

int main() {
    std::printf("TenQ properties\n");
    light_equals_full();
    items_equal_nodes();
    invalid_inputs_are_refused();
    the_target_compare_is_inclusive_and_big_endian();
    templates_keep_exact_counts_and_distinct_registers();
    unused_operands_do_not_admit_a_template();
    cancelled_item_words_do_not_admit_a_template();
    repair_preserves_opcode_counts_and_uses_the_first_donor();
    fallback_guarantees_the_unique_word_for_every_source_opcode_and_position();
    epochs_rotate_tables_and_values();
    mining_finds_the_first_counter_under_the_target();
    counter_ranges_and_lengths_are_checked();
    std::printf(failures ? "%d failures\n" : "all checks pass\n", failures);
    return failures ? 1 : 0;
}
