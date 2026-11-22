/* tslint:disable */
/* eslint-disable */

export class Miner {
    free(): void;
    [Symbol.dispose](): void;
    aheadCache(): Uint32Array;
    aheadEpochSeed(): Uint8Array;
    /**
     * The next epoch's round templates as WGSL.
     */
    aheadTemplates(): string;
    blockTarget(): Uint8Array;
    /**
     * Builds one part of the epoch's dataset for full mode, false when none is left to claim. Workers
     * sharing a threads build's memory split the parts; hashing uses the cache until the last is done.
     */
    buildDataset(): boolean;
    /**
     * The light cache: the GPU builds the dataset from it, or in light mode hashes from it.
     */
    cache(): Uint32Array;
    /**
     * A counter another backend reported: its share, or `undefined` when its value misses the target.
     */
    check(unit: number, counter: bigint): Share | undefined;
    /**
     * cSHAKE256 prefix states of the lane digests and the final hash, as 100 little-endian words.
     */
    cshakePrefix(): Uint32Array;
    epochSeed(): Uint8Array;
    /**
     * GPU job of `unit`: midstate (50 words), last block (34) and share target (8), little-endian.
     */
    jobWords(unit: number): Uint32Array;
    /**
     * `address` is the mining address of the login; with `allowPool`, work may pay the address a
     * pool announced in its subscribe result, as `tenrai-miner --pool` allows.
     */
    constructor(address: string, allow_pool: boolean);
    /**
     * The nonce `mining.submit` takes for one counter, as hex.
     */
    nonce(unit: number, counter: bigint): string;
    /**
     * The `params` of a `mining.notify`, as JSON. True when the epoch's tables were built anew;
     * a GPU backend uploads them again then.
     */
    notify(params: string): boolean;
    /**
     * The 323 bytes TenQ hashes for `unit` with counter zero; counters go into bytes 259..267
     * little-endian.
     */
    preimage(unit: number): Uint8Array;
    /**
     * One step of the next epoch: its cache first, then in full mode one dataset part per call; false when done.
     */
    prepareAhead(): boolean;
    /**
     * Tries `count` counters of `unit` from `counter`, at most 1,048,576; the first share, or `undefined`.
     */
    search(unit: number, counter: bigint, count: number): Share | undefined;
    /**
     * Full (the default) hashes from the dataset once it is built, light always from the cache.
     */
    setFull(full: boolean): void;
    /**
     * On (the default), the next epoch is prepared from 1024 cuts before it starts, so mining goes on at the switch.
     */
    setPrefetch(prefetch: boolean): void;
    /**
     * The `result` of the `mining.subscribe` answer, as JSON.
     */
    subscribed(result: string): void;
    /**
     * The share target as 32 bytes; a value at or below it is a share.
     */
    target(): Uint8Array;
    /**
     * The epoch's round templates as WGSL.
     */
    templates(): string;
    /**
     * The TenQ value of one counter, as hex.
     */
    value(unit: number, counter: bigint): string;
    /**
     * The epoch `prepareAhead` works on now, or `undefined`.
     */
    readonly aheadDue: number | undefined;
    /**
     * The next epoch's number once its cache exists, for a GPU that builds its dataset ahead.
     */
    readonly aheadEpoch: number | undefined;
    /**
     * Share of the next epoch's dataset built so far, 0 to 1.
     */
    readonly aheadProgress: number;
    /**
     * The dataset's size in bytes, a power of two.
     */
    readonly datasetBytes: number | undefined;
    /**
     * Share of the dataset built, 0 to 1.
     */
    readonly datasetProgress: number;
    readonly epoch: number | undefined;
    /**
     * Whether hashing uses the dataset now.
     */
    readonly full: boolean;
    /**
     * The height the work builds on.
     */
    readonly height: bigint | undefined;
    readonly jobId: string | undefined;
    readonly networkDifficulty: number | undefined;
    /**
     * Cache rows read per dataset node.
     */
    readonly nodeReads: number | undefined;
    readonly poolAddress: string | undefined;
    readonly profile: number | undefined;
    readonly rounds: number | undefined;
    readonly shareDifficulty: number | undefined;
}

export class Share {
    private constructor();
    free(): void;
    [Symbol.dispose](): void;
    /**
     * The value also meets the block target.
     */
    readonly block: boolean;
    readonly counter: bigint;
    readonly jobId: string;
    /**
     * For `mining.submit`: `[worker, jobId, nonce]`.
     */
    readonly nonce: string;
    readonly value: string;
}

/**
 * The work identity miners send in the mandatory subscribe handshake.
 */
export function powAlgorithmId(): number;

/**
 * The memory of a threads build, for the workers that join it.
 */
export function sharedMemory(): any;

export function specRevision(): number;

export type InitInput = RequestInfo | URL | Response | BufferSource | WebAssembly.Module;

export interface InitOutput {
    readonly __wbg_miner_free: (a: number, b: number) => void;
    readonly __wbg_share_free: (a: number, b: number) => void;
    readonly miner_aheadCache: (a: number) => [number, number, number, number];
    readonly miner_aheadDue: (a: number) => number;
    readonly miner_aheadEpoch: (a: number) => number;
    readonly miner_aheadEpochSeed: (a: number) => [number, number, number, number];
    readonly miner_aheadProgress: (a: number) => number;
    readonly miner_aheadTemplates: (a: number) => [number, number, number, number];
    readonly miner_blockTarget: (a: number) => [number, number, number, number];
    readonly miner_buildDataset: (a: number) => [number, number, number];
    readonly miner_cache: (a: number) => [number, number, number, number];
    readonly miner_check: (a: number, b: number, c: bigint) => [number, number, number];
    readonly miner_cshakePrefix: (a: number) => [number, number];
    readonly miner_datasetBytes: (a: number) => [number, number];
    readonly miner_datasetProgress: (a: number) => number;
    readonly miner_epoch: (a: number) => number;
    readonly miner_epochSeed: (a: number) => [number, number, number, number];
    readonly miner_full: (a: number) => number;
    readonly miner_height: (a: number) => [number, bigint];
    readonly miner_jobId: (a: number) => [number, number];
    readonly miner_jobWords: (a: number, b: number) => [number, number, number, number];
    readonly miner_networkDifficulty: (a: number) => [number, number];
    readonly miner_new: (a: number, b: number, c: number) => [number, number, number];
    readonly miner_nodeReads: (a: number) => number;
    readonly miner_nonce: (a: number, b: number, c: bigint) => [number, number, number, number];
    readonly miner_notify: (a: number, b: number, c: number) => [number, number, number];
    readonly miner_poolAddress: (a: number) => [number, number];
    readonly miner_preimage: (a: number, b: number) => [number, number, number, number];
    readonly miner_prepareAhead: (a: number) => [number, number, number];
    readonly miner_profile: (a: number) => number;
    readonly miner_rounds: (a: number) => number;
    readonly miner_search: (a: number, b: number, c: bigint, d: number) => [number, number, number];
    readonly miner_setFull: (a: number, b: number) => void;
    readonly miner_setPrefetch: (a: number, b: number) => void;
    readonly miner_shareDifficulty: (a: number) => [number, number];
    readonly miner_subscribed: (a: number, b: number, c: number) => [number, number];
    readonly miner_target: (a: number) => [number, number, number, number];
    readonly miner_templates: (a: number) => [number, number, number, number];
    readonly miner_value: (a: number, b: number, c: bigint) => [number, number, number, number];
    readonly powAlgorithmId: () => number;
    readonly share_block: (a: number) => number;
    readonly share_counter: (a: number) => bigint;
    readonly share_jobId: (a: number) => [number, number];
    readonly share_nonce: (a: number) => [number, number];
    readonly share_value: (a: number) => [number, number];
    readonly specRevision: () => number;
    readonly sharedMemory: () => any;
    readonly memory: WebAssembly.Memory;
    readonly __wbindgen_externrefs: WebAssembly.Table;
    readonly __externref_table_dealloc: (a: number) => void;
    readonly __wbindgen_free: (a: number, b: number, c: number) => void;
    readonly __wbindgen_malloc: (a: number, b: number) => number;
    readonly __wbindgen_realloc: (a: number, b: number, c: number, d: number) => number;
    readonly __wbindgen_thread_destroy: (a?: number, b?: number, c?: number) => void;
    readonly __wbindgen_start: (a: number) => void;
}

export type SyncInitInput = BufferSource | WebAssembly.Module;

/**
 * Instantiates the given `module`, which can either be bytes or
 * a precompiled `WebAssembly.Module`.
 *
 * @param {{ module: SyncInitInput, memory?: WebAssembly.Memory, thread_stack_size?: number }} module - Passing `SyncInitInput` directly is deprecated.
 * @param {WebAssembly.Memory} memory - Deprecated.
 *
 * @returns {InitOutput}
 */
export function initSync(module: { module: SyncInitInput, memory?: WebAssembly.Memory, thread_stack_size?: number } | SyncInitInput, memory?: WebAssembly.Memory): InitOutput;

/**
 * If `module_or_path` is {RequestInfo} or {URL}, makes a request and
 * for everything else, calls `WebAssembly.instantiate` directly.
 *
 * @param {{ module_or_path: InitInput | Promise<InitInput>, memory?: WebAssembly.Memory, thread_stack_size?: number }} module_or_path - Passing `InitInput` directly is deprecated.
 * @param {WebAssembly.Memory} memory - Deprecated.
 *
 * @returns {Promise<InitOutput>}
 */
export default function __wbg_init (module_or_path?: { module_or_path: InitInput | Promise<InitInput>, memory?: WebAssembly.Memory, thread_stack_size?: number } | InitInput | Promise<InitInput>, memory?: WebAssembly.Memory): Promise<InitOutput>;
