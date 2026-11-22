# TenQ work function

TenQ 1.0.0 uses algorithm ID `0x03` and specification revision `9`.
The epoch seed binds the revision. The node's Rust engine and template
generator are the reference implementation.

## 1. Notation

- Words are 32-bit unsigned integers, Keccak lanes 64-bit. Arithmetic is modulo 2^32 or 2^64 as the type says. `^` is
  XOR, `&` AND, `|` OR, `~` NOT, `>>` and `<<` logical shifts.
- `rotl32(x, n)` rotates left by `n mod 32`, `rotl64(x, n)` by `n mod 64`.
- `le32(b)` and `le64(b)` read 4 and 8 bytes little-endian; `LE(w...)` is the little-endian byte string of words.
- `‖` is concatenation, `a[i..j]` the half-open range.
- `GOLD = 0x9e3779b97f4a7c15`, `FF51 = 0xff51afd7ed558ccd`.

## 2. Primitives

### 2.1 Keccak-f[1600] and SHAKE256

Keccak-f[1600] and SHAKE256 as in FIPS 202 (rate 136 bytes). `SHAKE256-T(tag, data, n)` is SHAKE256 of `tag ‖ data`
with `n` output bytes. Each tag has one use, always with fixed-length data:

| Tag | Data | Output |
|---|---|---|
| `TENRAI/TENQ/EPOCH` | chain (48) ‖ le32(profile) ‖ le32(9) ‖ le32(epoch) | 64 bytes, the epoch seed |
| `TENRAI/TENQ/CACHE` | epoch seed (64) ‖ le32(profile) | 128 bytes, cache row 0 |
| `TENRAI/TENQ/TEMPLATES` | epoch seed (64) | 8 bytes, the template generator key |
| `TENRAI/TENQ/ATTEMPT` | preimage (323) | 64 bytes, the attempt seed |
| `TENRAI/TENQ/DIGEST` | LE(words) | 32 bytes, cache and dataset digests of the vectors; not part of the hash |

### 2.2 cSHAKE256

cSHAKE256(X, L, N, S) as in NIST SP 800-185, with an empty function name `N`:

| S | X | L |
|---|---|---|
| `TENRAI/TENQ/LANE` | le32(lane) ‖ LE(32 scratchpad words), 132 bytes | 256 bits |
| `TENRAI/TENQ/FINAL` | attempt seed (64) ‖ le32(profile) ‖ LE(512 register words) ‖ 32 lane digests, 3140 bytes | 256 bits |

The engine checks its cSHAKE256 against SP 800-185 samples 3 and 4.

### 2.3 Word functions

```
mix32(x):      x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; return x ^ (x >> 16)
splitmix64(x): x += GOLD; x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9; x = (x ^ (x >> 27)) * 0x94d049bb133111eb;
               return x ^ (x >> 31)
fold64(v):     low32(v) ^ high32(v)
mulhi32(a, b): high 32 bits of the 64-bit product
```

### 2.4 compress32

`compress32(in[32], d0, d1)`: a Keccak-f[1600] state with lanes 0..15 = `in` as pairs `in[2i] | in[2i+1] << 32`,
lane 16 = `d0`, lane 17 = `d1`, lane `i` = `GOLD * (i + 1)` for `i` in 18..24; one permutation; the output is lanes
0..15 as 32 words. It is the first block of a Keccak sponge with 448 constant inner bits, truncated to 1024 bits.

## 3. Parameters

| Profile | Identifier | Cache | Reads per node | Dataset | Rounds |
|---|---|---|---|---|---|
| `test` | `0x54454E01` | 2^20 bytes | 32 | 2^22 bytes | 64 |
| `bench` | `0x54454E02` | 2^24 bytes | 32 | 2^26 bytes | 256 |
| `prod2g` | `0x54454E10` | 2^28 bytes (256 MiB) | 352 | 2^31 bytes (2 GiB) | 128 |

Fixed in all profiles: 32 lanes of 16 registers, nodes of 32 words (128 bytes), items of 8 nodes (256 words, 1 KiB) of
which each lane takes 8 words, a scratchpad of 1024 words (32 per lane), 16 templates of 12 operations per epoch,
34,560 heights per epoch, one cache pass. The cache has `R = cache / 128` rows, the dataset `N = dataset / 128` nodes
and `M = N / 8` items; `item_mask = M - 1`, `row_mask = R - 1`.

## 4. Preimage

323 bytes: `TRAI_POW_V1` (0..11), the 48-byte chain identifier (11..59), the header version (59..61), the algorithm
identifier 0x03 (61), the work reference (62..110), then the header fields up to the nonce (259..291) and the
extranonce (291..323). A preimage is evaluated only when the prefix and the algorithm identifier match; every other
byte enters through the attempt seed.

## 5. Epoch seed, cache and dataset

`epoch = floor(anchor_height / 34560)`; `E = SHAKE256-T(EPOCH, chain ‖ le32(profile) ‖ le32(9) ‖ le32(epoch), 64)`,
`ea = le64(E[0..8])`, `eb = le64(E[8..16])`. The chain is the same 48 bytes as preimage[11..59].

**Cache** `C[0..R][0..32]`:

```
C[0][0..32] = the first 128 bytes of SHAKE256-T(CACHE, E ‖ le32(profile)) as 32 words
for rows i from 1 to R - 1:
    prev = i - 1
    j1 = (C[prev][0] * i) >> 32;  j2 = (C[prev][1] * i) >> 32          (64-bit products)
    salt = i * 0x85ebca6b
    for w in 0..32:
        C[i][w] = mix32((C[prev][w] + C[j1][w]) ^ salt ^ w) ^ rotl32(C[j2][(w + 13) mod 32], w)
```

Both `j1` and `j2` are below `i`, so each row needs the rows before it.

**Dataset node** `n` (0 ≤ n < N), two chains `c` in {0, 1}, `reads` from the profile:

```
(key, salt) = c == 0 ? (ea, low32(eb)) : (eb, low32(ea) ^ 0x6a09e667)
x = key ^ (n * GOLD)
for w in 0..32: x = splitmix64(x + w); acc[w] = fold64(x)
link = mix32(n ^ salt)
for t in 0..reads/2:
    row = C[link & row_mask]; rot = 1 + (7t mod 31); shift = link >> 29
    for v in 0..8, i in 0..4: acc[4v+i] = rotl32(acc[4v+i] + row[4 * ((v + shift) mod 8) + i], rot)
    link = mix32(acc[t mod 32] ^ acc[(5t + 3) mod 32] ^ t * 0x85ebca6b)
both[w] = acc_0[w] ^ rotl32(acc_1[w], 16)
node(n) = compress32(both, ea ^ n, eb + n)
```

**Item** `k` = node(8k) ‖ … ‖ node(8k + 7). The dataset is all items in order; light evaluation computes items from
the cache when a round needs them and gives the same values.

## 6. Templates

```
key = le64(SHAKE256-T(TEMPLATES, E, 8)); rand(): key += GOLD; return splitmix64(key)
codes[i] = floor(i * 16 / 192) for i in 0..192                   (each opcode 12 times)
for i from 191 down to 1: j = (rand() * (i + 1)) >> 64; swap codes[i], codes[j]       (128-bit product)
read_mask = [3,5,3,3,7,7,7,3,7,7,7,7,7,7,7,7]
bij_mask  = [3,5,3,1,3,7,1,3,1,1,7,7,1,3,1,7]                  (bits x=1, y=2, z=4)
source_bijective(code) = (bij_mask[code] & 6) != 0
count[t] = number of source_bijective codes in slots 12t..12t+12
for t in 0..16, if count[t] == 0:
    donor = first index i in 0..192 with source_bijective(codes[i]) and count[floor(i/12)] > 1
    swap codes[12t], codes[donor]; count[t] += 1; count[floor(donor/12)] -= 1
for template t in 0..16:
    for attempt in 0..64:
        dsts = [4,5,...,15]; for i from 11 down to 1: j = (rand() * (i+1)) >> 64; swap dsts[i], dsts[j]
        for k in 0..12:
            h = rand(); dst = dsts[k]
            a = h & 15;        while a == dst: a = (a+1) & 15
            b = (h>>4) & 15;   while b == dst or b == a: b = (b+1) & 15
            op[t][k] = (codes[12t+k], dst, a, b, rot=1+((h>>8) mod31), imm=(h>>32)|1)
        if reads_item(op[t]): accept this attempt and continue with the next template
    if all64 attempts failed:
        inject = first k in 0..12 with source_bijective(codes[12t+k])
        others = [4,5,6,7,8,9,10,11,13,14,15]; next = 0
        for k in 0..12:
            dst = k == inject ? 12 : others[next++]
            a = k == inject and codes[12t+k] != 1 ? 2 : 0
            b = k == inject ? (codes[12t+k] == 1 ? 2 : 0) : 1
            op[t][k] = (codes[12t+k], dst, a, b, rot=1, imm=1)
```

The donor repair runs before any template is drawn and consumes no random values. There are 120
source-bijective instructions, so a donor exists for each empty template. Repair and fallback preserve every
opcode's global count. Random draws continue one stream across templates; the fallback consumes no values.

`reads_item` tracks two sets for every register: `deps`, conservative current-item word dependencies, and
`bij`, the words in which the register is proved bijective when the other current words and prior state are fixed.

```
deps[j] = bij[j] = 1<<j for j in 0..8; all other sets initially0; deps[9] = 1
for instruction(code,dst,a,b,rot,imm) in T, in order:
    regs = [dst,a,b]; next_deps = 0; next_bij = 0
    for input i in 0..3 with read_mask[code] & (1<<i):
        next_deps |= deps[regs[i]]
        if bij_mask[code] & (1<<i):
            other = OR of deps[regs[j]] for every other READ input j != i
            next_bij |= bij[regs[i]] & ~other
    deps[dst] = next_deps; bij[dst] = next_bij
accept iff (bij[12] & ~(deps[13]|deps[14])) |
           (bij[13] & ~(deps[12]|deps[14])) |
           (bij[14] & ~(deps[12]|deps[13])) != 0
```

The scratchpad read introduces a dependency on word0, but is not assumed bijective. The gate proves that
at least one current item word reaches exactly one of r12/r13/r14 bijectively; the other two are independent
of that word. Fixed rotation, XOR with independent terms and mix32 preserve this property. The lanes' item
word spans are disjoint and every scratchpad read precedes all writes, so the same conditional property holds
for their XOR before the next mix32. It excludes a globally constant next-item selector as a function of every
free current item word. It does not establish independence of actual dataset words or a memory lower bound.

**Operations** (`x = R[dst]`, `y = R[a]`, `z = R[b]`, `m = imm ^ salt`), each bijective in `x`:

| Code | New R[dst] | Code | New R[dst] |
|---|---|---|---|
| 0 | x + (y ^ m) | 8 | x ^ (y < z ? m : ~m) |
| 1 | x - (z + m) | 9 | x + (y >> (z & 31)) + m |
| 2 | x ^ rotl32(y, rot) ^ m | 10 | rotl32(x ^ z, rot) + mix32(y + m) |
| 3 | x * (y \| 1) | 11 | x + y + z + m |
| 4 | rotl32(x + y, z + rot) ^ m | 12 | x ^ (min(y, z) + m) |
| 5 | mix32(x ^ y ^ m) + z | 13 | (x * (z \| 1)) ^ rotl32(y, rot) |
| 6 | x + mulhi32(y \| 1, z ^ m) | 14 | x + (max(y, z ^ m) ^ rotl32(y, rot)) |
| 7 | bswap32(x) + (y ^ m) | 15 | rotl32(x, rot) ^ (y + z) ^ m |

## 7. Evaluation of one attempt

**Seed and state.** `S = SHAKE256-T(ATTEMPT, preimage, 64)`, `sa = le64(S[0..8])`, `sb = le64(S[8..16])`,
`sw[i] = le32(S[4i..4i+4])`.

```
scratch[i] = fold64(splitmix64(sa + i * GOLD) ^ splitmix64(sb ^ i * FF51))             for i in 0..1024
for lane l in 0..32: x = sa ^ splitmix64(sb + (l << 32))
    for j in 0..16: x = splitmix64(x + GOLD + j + l * 0x100000001b3)
                    R[l][j] = mix32(fold64(x) ^ sw[(l + j) mod 16] ^ l * 0x85ebca6b ^ j * 0xc2b2ae35)
contrib(l) = mix32(R[l][12] ^ rotl32(R[l][13], l) ^ R[l][14] ^ (l + 1) * 0x9e3779b9)
prev = XOR of contrib(l) over all lanes;  idx = mix32(prev ^ sw[0]) & item_mask
```

**Round** `t` in `0..rounds`:

1. `I` = item(idx). Lane `l` takes `w_l = I[8l..8l+8]`.
2. For all lanes first: `R[l][j] ^= w_l[j]` for `j` in 0..8, then `s_l = scratch[(R[l][8] ^ w_l[0]) & 1023]`. Every
   read of this step happens before any write of step 4.
3. `T = template[(prev >> 20) & 15]`.
4. For each lane: `R[l][9] += s_l`; `salt = t * 0x9e3779b9 ^ l * 0x85ebca6b`; apply the 12 operations of `T` in order;
   `scratch[32l + (R[l][10] & 31)] ^= R[l][11]`; `c_l = contrib(l)`. A lane writes only its own 32 scratchpad words.
5. `next = XOR of all c_l`; `o1 = 1 + (next & 15)`, `o2 = 16 + ((next >> 4) & 15)`;
   `R[l][15] = rotl32(R[l][15] ^ c_{(l + o1) mod 32}, 13) + c_{(l + o2) mod 32}` for every lane.
6. `idx = mix32(next ^ sw[t mod 16] ^ t ^ 0x6a09e667) & item_mask`; `prev = next`.

**Work value.**

```
z_l = cSHAKE256(le32(l) ‖ LE(scratch[32l..32l+32]), 256, "", "TENRAI/TENQ/LANE")        for l in 0..32
V   = cSHAKE256(S ‖ le32(profile) ‖ LE(R[0][0..16]) ‖ ... ‖ LE(R[31][0..16]) ‖ z_0 ‖ ... ‖ z_31, 256, "", "TENRAI/TENQ/FINAL")
```

The attempt meets the target `T` (32 bytes) when `V ≤ T`, compared byte by byte from byte 0.

## 8. Conformance

`vectors/tenq_vectors.json` lists, for the test profile at epochs 0, 1, 7 and 1000, the epoch seed, the cache and
dataset digests and the work values of the fixture and of 16 nonce and extranonce variants (full and light agree);
for bench at epoch 7 the same with 8 variants; for prod2g at epochs 0, 1 and 7 the epoch seed, the cache digest and
light values, and at epoch 1 the dataset digest.

Implementation notes, not normative: GPU kernels start the attempt seed from a host midstate after the first two
SHAKE256 blocks and write the counter into nonce bytes 0..8 of the third; they start both cSHAKE256 uses from the
state after the constant first block, so a lane digest is one permutation and the final value 24.
