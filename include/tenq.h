#ifndef TENRAI_TENQ_H
#define TENRAI_TENQ_H
#include <stddef.h>
#include <stdint.h>

/* Keep caller-owned buffers valid for the call. Evaluations can share read-only epoch data.
 * Work values and targets are big-endian. An int result is 1 on success and 0 on failure. */
#ifdef __cplusplus
extern "C" {
#endif

#define TENQ_POW_PREIMAGE_BYTES 323u
#define TENQ_WORK_VALUE_BYTES 32u
#define TENQ_NODE_WORDS 32u
#define TENQ_ITEM_NODES 8u
#define TENQ_ITEM_WORDS 256u
#define TENQ_LANES 32u
#define TENQ_REGS 16u
#define TENQ_SCRATCH_WORDS 1024u
#define TENQ_SCRATCH_LANE_WORDS 32u
#define TENQ_TEMPLATES 16u
#define TENQ_TEMPLATE_OPS 12u

#define TENQ_OFF_CHAIN 11u
#define TENQ_OFF_ALGO 61u
#define TENQ_OFF_WORKREF 62u
#define TENQ_OFF_NONCE 259u
#define TENQ_OFF_EXTRANONCE 291u

#define TENQ_ALGORITHM_ID 0x03u
#define TENQ_SPEC_REVISION 9u
#define TENQ_VERSION_STRING "1.0.0"

#define TENQ_EPOCH_HEIGHTS 34560ull

typedef struct {
    uint32_t id;
    uint32_t cache_log2_bytes;
    uint32_t cache_mix_passes;
    uint32_t node_reads;
    uint32_t dataset_log2_bytes;
    uint32_t rounds;
} tenq_profile;

#define TENQ_PROFILE_TEST 0x54454E01u
#define TENQ_PROFILE_BENCH 0x54454E02u
#define TENQ_PROFILE_PROD2G 0x54454E10u

int tenq_profile_get(uint32_t id, tenq_profile *out);
uint64_t tenq_cache_bytes(uint32_t id);
uint64_t tenq_cache_words(uint32_t id);
uint64_t tenq_dataset_bytes(uint32_t id);
uint64_t tenq_dataset_words(uint32_t id);

int tenq_epoch_of_anchor_height_checked(uint64_t anchor_height, uint32_t *out_epoch);

int tenq_epoch_seed(uint32_t profile_id, const uint8_t chain_id[48], uint32_t epoch, uint8_t out[64]);

int tenq_cache_make(uint32_t profile_id, const uint8_t chain_id[48], uint32_t epoch, uint32_t *cache,
                    uint64_t cache_words);

int tenq_dataset_node_checked(uint32_t profile_id, const uint32_t *cache, uint64_t cache_words,
                              const uint8_t epoch_seed[64], uint32_t index, uint32_t out[32]);

/* Builds all eight nodes together to overlap cache reads. */
int tenq_dataset_item_checked(uint32_t profile_id, const uint32_t *cache, uint64_t cache_words,
                              const uint8_t epoch_seed[64], uint32_t item, uint32_t out[256]);

/* Parallel when built with OpenMP. */
int tenq_dataset_make(uint32_t profile_id, const uint32_t *cache, uint64_t cache_words,
                      const uint8_t epoch_seed[64], uint32_t *dataset, uint64_t dataset_words);

/* Vector digests use SHAKE256("TENRAI/TENQ/DIGEST" || little-endian words, 32). */
void tenq_words_digest(const uint32_t *words, uint64_t count, uint8_t out[32]);

/* Use epoch data from the resolved work anchor. */
int tenq_evaluate(uint32_t profile_id, const uint8_t pow_preimage[TENQ_POW_PREIMAGE_BYTES],
                  const uint8_t epoch_seed[64], const uint32_t *dataset, uint64_t dataset_words,
                  uint8_t work_value[TENQ_WORK_VALUE_BYTES]);

int tenq_evaluate_light(uint32_t profile_id, const uint8_t pow_preimage[TENQ_POW_PREIMAGE_BYTES],
                        const uint8_t epoch_seed[64], const uint32_t *cache, uint64_t cache_words,
                        uint8_t work_value[TENQ_WORK_VALUE_BYTES]);

int tenq_meets_target(const uint8_t work_value[32], const uint8_t target[32]);

int tenq_verify(uint32_t profile_id, const uint8_t pow_preimage[TENQ_POW_PREIMAGE_BYTES], const uint8_t target[32],
                const uint8_t epoch_seed[64], const uint32_t *dataset, uint64_t dataset_words,
                uint8_t work_value_out[32]);

int tenq_verify_light(uint32_t profile_id, const uint8_t pow_preimage[TENQ_POW_PREIMAGE_BYTES],
                      const uint8_t target[32], const uint8_t epoch_seed[64], const uint32_t *cache,
                      uint64_t cache_words, uint8_t work_value_out[32]);

/* The first eight nonce bytes hold the little-endian counter. Ranges cannot wrap. */
int tenq_mine_cpu(uint32_t profile_id, const uint8_t base_pow_preimage[TENQ_POW_PREIMAGE_BYTES],
                  uint64_t start_counter, uint64_t attempts, const uint8_t target[32], const uint8_t epoch_seed[64],
                  const uint32_t *dataset, uint64_t dataset_words, uint64_t *winning_counter,
                  uint8_t winning_value[32]);

/* Keccak states after the constant blocks of the lane and final hashes, in that order. */
void tenq_cshake_prefix_states(uint64_t out[50]);

/* SHAKE256 midstate and padded third block. Kernels XOR the counter into bytes 6..14. */
void tenq_attempt_midstate(const uint8_t pow_preimage[TENQ_POW_PREIMAGE_BYTES], uint64_t mid[25],
                           uint64_t last[17]);

typedef struct {
    uint32_t op, dst, a, b, rot, imm;
} tenq_ins;

void tenq_templates(const uint8_t epoch_seed[64], tenq_ins out[TENQ_TEMPLATES * TENQ_TEMPLATE_OPS]);

/* Returns the kernel template text length. Writes it when capacity also fits the terminator. */
size_t tenq_templates_c(const uint8_t epoch_seed[64], char *out, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
