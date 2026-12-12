# O test environment: build the node and walk the flows

This folder lets one machine build the O node and test its logic and flows on a private
network of 2 to 4 nodes. Nothing here connects to a real network, and nothing here measures
speed.

## 1. Build

    contrib/o-testenv/build.sh

No root and no system Boost are needed: Boost, libevent and SQLite are built from the
repository's own `depends/` folder. Needs `gcc`/`g++`, `make`, `curl`, `patch`, `pkg-config`,
`python3`, `cmake` and `ninja` on the PATH (the last two install without root:
`uv tool install cmake && uv tool install ninja`). The result is `bin/bitcoind` and
`bin/bitcoin-cli` in the build folder. The unit-test binary is not built unless
`BUILD_TESTS=ON` is set; the GitHub CI builds and runs it.

## 2. Run the flow tests

    contrib/o-testenv/run_flow_tests.py --build <build dir>

It runs the seven tests below one after the other and writes `REPORT.md`, one `.json` and
one `.log` per test into `<build dir>/o_flow_reports/<time>/`. To run one test:

    contrib/o-testenv/run_flow_tests.py --build <build dir> feature_o_flow_measurement

The standard runner works too: `<build dir>/test/functional/test_runner.py feature_o_flow_network.py`.

| Test | Nodes | What it walks |
|---|---:|---|
| `feature_o_databases.py`, `feature_o_blockchain_sync.py` | 1, 2 | the two tests that existed before: the O databases open, stay in step, survive a restart |
| `feature_o_flow_network.py` | 4 | blocks, a payment, a restart, a network split with a reorganisation, a rollback, 160 blocks past the stabilization window |
| `feature_o_flow_rpc_surface.py` | 2 | which O commands the node offers, their help, their answer to a bad call, their documented result |
| `feature_o_flow_measurement.py` | 2 | user verification, invitation, water price, exchange rate, validation as real transactions; what the other node makes of each |
| `feature_o_flow_stabilization.py` | 3 | currencies, rates, stability status and stabilization hash per block; whether a command given to one node makes the nodes disagree |
| `feature_o_flow_volume.py` | 3 | 600 payments and 60 O transactions (`O_FLOW_PAYMENTS`, `O_FLOW_OTX` change the counts); the nodes must still agree |

## 3. How to read a result

Every step has an id (`INV-05`) and ends as one of:

- **PASS**: the step did what the flow needs.
- **FAIL**: it raised an error or gave another result. The detail column quotes the node.
- **BLOCKED**: an earlier step it depends on did not pass, so it was not run.

`test/functional/o_flow_known_issues.json` lists the steps known to fail on this code base,
each with its cause. A test exits with an error only when a step fails that is **not** in that
list, so a red run means something new broke. When a listed step passes, the report says
"now passing": remove it from the list in the same change that fixed it.

The tests judge agreement between nodes and the path of each transaction. They do not judge
the economics (which currency is unstable, how much is minted).

Two things the tests do on purpose:

- Nodes run with `-rpcdoccheck=0`, so that a command whose result differs from its own
  documentation still answers and the flow can be followed. Step `RPC-07` lists those commands.
- An O transaction the relay rules refuse is placed in a block directly, so that the steps
  after it can still be observed. The refusal itself is a step of its own (`INV-03`).

## 4. Adding a step

In a test, `flow.check("ID", "what it checks", function, needs=["EARLIER-ID"])`. The function
returns a value on success and raises on failure. `flow.fact("name", value)` records an
observation that is reported and not judged. Helpers are in `test/functional/o_flow.py`.
