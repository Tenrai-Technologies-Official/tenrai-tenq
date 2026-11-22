# TenQ in the browser

`tenrai_tenq_wasm.js` provides the CPU `Miner` from the node's
`tenrai-tenq-wasm` crate. `tenq-webgpu.js` and `tenq-shader.js` provide
WebGPU mining with shaders built for the current epoch.

```js
import init, { Miner, powAlgorithmId, specRevision } from "./tenrai_tenq_wasm.js";
import { TenqGpu, selfTest } from "./tenq-webgpu.js";

await init();
const miner = new Miner(address, allowPool);
miner.subscribed(JSON.stringify(subscribeResult));
miner.notify(JSON.stringify(notifyParams));

const gpu = await TenqGpu.open();
await gpu.prepare(miner);
await selfTest(gpu, miner, unit, 16);
gpu.setJob(miner, unit);
const { found } = await gpu.search(0n, 4096);
const shares = found.map((counter) => miner.check(unit, counter)).filter(Boolean);
```

The application supplies the reward address, selected work unit and Stratum
responses. Subscribe with `[agent, tag, powAlgorithmId(), specRevision()]`.
The reply must identify the algorithm, revision and 48-byte chain ID. The
bindings check these before building epoch data. Submit only shares returned
by `Miner.check()`.

Development uses the 4 MiB test dataset. Mainnet and testnet use the 2 GiB
dataset or the 256 MiB light cache. On the CPU, `setFull(false)` selects
light mode. For WebGPU, call `prepare(miner, progress, { light: true })`.

When `miner.aheadDue` signals the next epoch, call `miner.prepareAhead()`
in steps between searches. WebGPU has its own `prepareAhead(miner, { light })`.
A return value of `false` ends preparation. With `notify()` returning
`true`, `gpu.adoptAhead(miner, progress, { light })` switches to the prepared
epoch if available. Use `gpu.prepare(miner)` to build it on demand. Prefetch can
run out of memory, especially when both epochs would need full datasets.

CPU workers call `buildDataset()` in the `tenrai_tenq_wasm_threads.*` build
to fill one shared dataset.
Serve the assets from the page's origin with CSP `'wasm-unsafe-eval'`.
For shared memory, set `Cross-Origin-Opener-Policy: same-origin` and
`Cross-Origin-Embedder-Policy: require-corp`. The first worker calls
`init({ module_or_path })` and passes the compiled module and
`sharedMemory()` to other workers for `initSync({ module, memory })`.

Protocol 2 accepts direct and threshold reward addresses (profiles 1 and 2).
The bindings reject native timelock, hashlock and HTLC reward addresses.
