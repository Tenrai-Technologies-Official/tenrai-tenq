# TenQ

TenQ is the proof-of-work function used by TRAIDAG. This release implements
specification revision 9 with algorithm ID `0x03`. It hashes a 323-byte
preimage and accepts a 256-bit value at or below the work anchor's target.

## Build

Use a C++17 compiler and CMake 3.18 or later. OpenMP is optional. CMake
builds the CUDA tool when the toolkit is installed. The OpenCL tool loads
the runtime at launch.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

For a CPU-only build, set `-DTENQ_BUILD_CUDA=OFF -DTENQ_BUILD_OPENCL=OFF`.
`cmake --install build --prefix <prefix>` installs the header, library and
CMake package. Link against `TenQ::tenq`.

The standalone Rust crate has no dependencies.

```sh
cargo build --locked --release --manifest-path rust/Cargo.toml
cargo clippy --locked --manifest-path rust/Cargo.toml --all-targets -- -D warnings
```

## Profiles

| Profile | ID | Cache | Dataset | Cache reads per node | Rounds |
| --- | --- | ---: | ---: | ---: | ---: |
| `prod2g` | `0x54454E10` | 256 MiB | 2 GiB | 352 | 128 |
| `bench` | `0x54454E02` | 16 MiB | 64 MiB | 32 | 256 |
| `test` | `0x54454E01` | 1 MiB | 4 MiB | 32 | 64 |

Each round reads a 1 KiB dataset item. Light evaluation reconstructs that
item from the cache. Both paths return the same value. An epoch spans 34,560
finalized heights, and the network selects the profile.

## Tools

```sh
./build/tenq_cli selftest --profile test
./build/tenq_cli digest --profile test --count 512
cargo run --locked --release --manifest-path rust/Cargo.toml -- test 512
```

Visual Studio places the executables in `build/Release`. The
`tenq_cuda` and `tenq_opencl` tools check the device kernels against the
CPU. `tenq_bench` measures CPU throughput. See [browser integration](web/README.md) for
WASM and WebGPU.

## Integration and release checks

Resolve the work reference against finalized state before calling
`tenq_verify()` or `tenq_verify_light()`. Use the chain, profile, epoch
and target from that anchor. See the [integration guide](docs/INTEGRATION.md),
[specification](docs/SPEC.md) and [security model](SECURITY.md).

The [vectors](vectors/tenq_vectors.json) come from the node engine. For a
release, use Python 3.9 or later with the Rust, CUDA and OpenCL toolchains.
Keep the Rust engine and template generator in sync with the node's copies.

```sh
python3 scripts/check_release.py --production --require-gpu --require-rust
python3 scripts/determinism_matrix.py
```

The production suite builds the 2 GiB dataset. CTest's `audit` label covers
statistical and fault-injection checks. Ordinary CTest runs can skip an
unavailable GPU. The strict release command requires both GPU backends.
The [release manifest](RELEASE_MANIFEST.json) lists SHA-256 hashes of the files.

Licensed under [Apache 2.0](LICENSE).
