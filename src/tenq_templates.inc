constexpr uint32_t TEMPLATE_READ_MASK[16] = {3, 5, 3, 3, 7, 7, 7, 3, 7, 7, 7, 7, 7, 7, 7, 7};
constexpr uint32_t TEMPLATE_BIJECTIVE_MASK[16] = {3, 5, 3, 1, 3, 7, 1, 3, 1, 1, 7, 7, 1, 3, 1, 7};
constexpr uint32_t TEMPLATE_RANDOM_DRAWS = 64;

bool source_bijective(uint32_t code) { return (TEMPLATE_BIJECTIVE_MASK[code] & 6u) != 0; }

// With other inputs fixed, one item word must map bijectively to a single address register.
bool reads_item(const tenq_ins *tpl) {
    uint32_t deps[REGS] = {}, bij[REGS] = {};
    for (uint32_t j = 0; j < 8; j++) deps[j] = bij[j] = 1u << j;
    deps[9] = 1u; // The scratch read depends on word0, but need not be bijective in it.
    for (uint32_t k = 0; k < TEMPLATE_OPS; k++) {
        const tenq_ins &ins = tpl[k];
        if (ins.op >= 16 || ins.dst >= REGS || ins.a >= REGS || ins.b >= REGS) return false;
        const uint32_t regs[3] = {ins.dst, ins.a, ins.b};
        const uint32_t read = TEMPLATE_READ_MASK[ins.op], invertible = TEMPLATE_BIJECTIVE_MASK[ins.op];
        uint32_t next_deps = 0, next_bij = 0;
        for (uint32_t input = 0; input < 3; input++) {
            if (!(read & (1u << input))) continue;
            next_deps |= deps[regs[input]];
            if (!(invertible & (1u << input))) continue;
            uint32_t other_deps = 0;
            for (uint32_t other = 0; other < 3; other++)
                if (other != input && (read & (1u << other))) other_deps |= deps[regs[other]];
            next_bij |= bij[regs[input]] & ~other_deps;
        }
        deps[ins.dst] = next_deps;
        bij[ins.dst] = next_bij;
    }
    return ((bij[12] & ~(deps[13] | deps[14])) | (bij[13] & ~(deps[12] | deps[14])) |
            (bij[14] & ~(deps[12] | deps[13]))) != 0;
}

// The 120 source-bijective slots guarantee a donor with a spare slot.
void repair_template_codes(uint32_t codes[TEMPLATES * TEMPLATE_OPS]) {
    uint32_t counts[TEMPLATES] = {};
    for (uint32_t i = 0; i < TEMPLATES * TEMPLATE_OPS; i++) counts[i / TEMPLATE_OPS] += source_bijective(codes[i]);
    for (uint32_t t = 0; t < TEMPLATES; t++) {
        if (counts[t]) continue;
        uint32_t donor = 0;
        while (donor < TEMPLATES * TEMPLATE_OPS &&
               (!source_bijective(codes[donor]) || counts[donor / TEMPLATE_OPS] <= 1)) donor++;
        if (donor == TEMPLATES * TEMPLATE_OPS) std::abort(); // Impossible for the canonical multiset.
        std::swap(codes[t * TEMPLATE_OPS], codes[donor]);
        counts[t]++;
        counts[donor / TEMPLATE_OPS]--;
    }
}

void fallback_template(const uint32_t codes[TEMPLATE_OPS], tenq_ins out[TEMPLATE_OPS]) {
    uint32_t inject = 0;
    while (inject < TEMPLATE_OPS && !source_bijective(codes[inject])) inject++;
    if (inject == TEMPLATE_OPS) std::abort(); // repair_template_codes established the source-bijective slot.
    const uint32_t others[TEMPLATE_OPS - 1] = {4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15};
    uint32_t next = 0;
    for (uint32_t k = 0; k < TEMPLATE_OPS; k++) {
        const uint32_t dst = k == inject ? 12 : others[next++];
        const uint32_t a = k == inject && codes[k] != 1 ? 2 : 0;
        const uint32_t b = k == inject ? (codes[k] == 1 ? 2 : 0) : 1;
        out[k] = {codes[k], dst, a, b, 1, 1};
    }
}
