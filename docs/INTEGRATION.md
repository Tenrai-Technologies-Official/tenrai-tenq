# Node and miner integration

## Verification

1. Check the header length, canonical encoding, chain, protocol and algorithm.
2. Resolve `work_ref` through finalized history. Use its target, work profile,
   specification revision and registration horizon.
3. Check parent and registration eligibility and resource limits.
4. Evaluate TenQ and compare the work value with the target.
5. Complete the TRAIDAG body, authorization and state checks.

Derive the epoch from `anchor_height / 34560` with
`tenq_epoch_of_anchor_height_checked()`. Derive the seed from that epoch and
context. Key shared epoch data by chain, revision, profile and epoch. Key
cached proof results by the full preimage and resolved context. A matching
buffer length alone gives no assurance about the cache contents.

## C API

The caller owns the input and output buffers. Keep inputs valid and immutable
during evaluation, and allocate separate output buffers of the declared size.
Use evaluation output only on success. Functions returning `int` return
`1` on success and `0` on rejection. For `tenq_mine_cpu()`, `0` can also
mean the search found no solution. The checked dataset node and item
functions leave the output untouched on invalid input.

Build datasets by item to overlap the cache reads of the eight nodes. Items
can be built independently once the sequential cache is ready. Concurrent
evaluations share read-only epoch data and each owns its registers and
scratchpad. Retain the previous epoch's data while its anchors or referenced
parents remain eligible.

The work value and target are unsigned big-endian byte strings. The 64-bit
search counter goes in the first eight nonce bytes in little-endian order.
The rest of the nonce and extranonce stay bound to the job. Counter ranges
cannot wrap.

## GPU kernels

At each epoch, replace the kernel's `tenq_templates.h` include with
`tenq_templates_c()` output. Use `tenq_attempt_midstate()` once per job
and pass the two prefix states from `tenq_cshake_prefix_states()`. Build
with `TENQ_LIGHT=1` to reconstruct items from the cache.

The OpenCL local-memory path targets OpenCL 1.2. The subgroup path requires
`cl_khr_subgroup_shuffle` and subgroup support on the device. Verify every
GPU result on the CPU before submission.

## Capacity and activation

Reuse verified headers, coalesce duplicate requests and bound worker queues
and pending parent fetches. Apply cheap checks before evaluating work. Use
epochs derived from accepted history to decide when to allocate a dataset.

For `B` blocks per second and `u` new parent proofs per block, size proof
verification for `B(1 + u)` plus admitted invalid work, with `0 <= u <= 16`.
Allow for light verification, catch-up and other node work when measuring
capacity.

[consensus/tenq-v1.json](../consensus/tenq-v1.json) identifies the work
profile. The chain manifest supplies genesis, identity and activation rules.
Validate each anchor with the target and revision under which it was opened.
