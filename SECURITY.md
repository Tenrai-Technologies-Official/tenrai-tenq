# Security model

TenQ checks a work value against a target. The node authenticates anchors,
selects the profile and enforces ledger rules. See the
[integration guide](docs/INTEGRATION.md) for the caller's checks.

## Assumptions

A miner can precompute epoch data and use any implementation or device that
produces the prescribed value. The template generator checks that, with other
inputs fixed, at least one word per lane maps bijectively to a single address
register. The combined lane contributions preserve that property for fixed
inputs.

Each attempt reads from the shared 2 GiB production dataset or reconstructs
items from the 256 MiB cache.

See the [specification](docs/SPEC.md) for the SHAKE256 and cSHAKE256 domains,
dataset compression and the inputs bound by the final work value.

## Deployment and reporting

Pin the chain identity, work profile and activation rules. Keep prior anchor
contexts for as long as they can validate work. Check accelerator finds with
the reference and retain the strict backend results for the release commit.

Report suspected defects privately to the maintainers. Include the source
revision, compiler, backend and affected profile. For a consensus mismatch,
include the epoch, preimage, expected value and observed value.
