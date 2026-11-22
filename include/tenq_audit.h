#ifndef TENRAI_TENQ_AUDIT_H
#define TENRAI_TENQ_AUDIT_H
#include "tenq.h"

#ifdef TENQ_AUDIT
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t at_round, lane, reg, xor_mask, target_scratch;
    uint32_t disable_scratch_write;
    uint32_t *index_log, *template_log;
    uint64_t log_len, log_cap;
    uint32_t probe_enable, probe_round, probe_out[8];
    uint32_t *scratch_reads, *scratch_writes;
} tenq_audit_hooks;

void tenq_audit_finish(uint32_t profile_id, const uint8_t seed[64], const uint32_t regs[TENQ_LANES * TENQ_REGS],
                       const uint32_t scratch[TENQ_SCRATCH_WORDS], uint8_t value[32]);

#ifdef __cplusplus
}
extern thread_local tenq_audit_hooks g_tenq_audit;
#endif
#endif
#endif
