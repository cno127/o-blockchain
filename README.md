# O Blockchain

> A water-price-based stablecoin system — **early-stage prototype, looking for contributors**

[![CI](https://github.com/cno127/o-blockchain/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/cno127/o-blockchain/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/license-MIT-blue.svg)](COPYING)
[![Status](https://img.shields.io/badge/status-prototype-yellow.svg)]()
[![Wiki](https://img.shields.io/badge/docs-wiki-blue.svg)](https://github.com/cno127/o-blockchain/wiki)
[![Bitcoin Core](https://img.shields.io/badge/based%20on-Bitcoin%20Core-orange.svg)](https://github.com/bitcoin/bitcoin)

## ⚠️ Development Status — read this first

**This is a research prototype, not production software.** It exists to explore
an idea, gather feedback, and attract collaborators. We are looking for
contributors, not customers.

- 🔬 **Stage**: architectural exploration on a fork of Bitcoin Core (the tree
  identifies itself as development version 29.99)
- 🧪 **Consensus code**: several consensus-critical problems are known and
  **openly tracked** — see [Current Status & Open Problems](#-current-status--open-problems)
- 📏 **No performance claims**: we publish measured numbers or nothing.
  Correctness comes before throughput.
- 🪙 **Nothing here has value**: there is no network, no coin and no sale. The
  mainnet genesis block is not mined.
- 📝 **Feedback and contributions welcome** — the open problems below are the
  best entry points

## 🌍 What is O Blockchain?

O Blockchain explores a monetary system where value is anchored to a universal
basic need instead of fiat or scarcity.

### Core Principles

- **💧 Water-price stability**: 1 O = the price of 1 liter of bottled water in
  the local market
- **🌍 One O currency per national currency** (O_USD, O_EUR, O_JPY, …) — 142
  currencies defined
- **📏 Measurement, not oracles**: users and bots submit water-price and
  exchange-rate measurements on-chain; validated by humans, averaged
  statistically
- **⚖️ Stabilization by incentives**: when market rates drift from measured
  water-price rates, new coins are minted to users of *stable* currencies,
  diluting unstable ones — the offender's sanction becomes the reward of the
  offended
- **👤 Proof of personhood**: one person = one identity, verified through
  multiple accepted methods (government ID, video call, document review,
  biometrics, third-party KYC — BrightID among them)
- **🔓 Open governance**: economic parameters are community decisions, not
  developer decisions

The design rationale is documented in the
[O article series](https://o.international/articles/) and in the
[GitHub Wiki](https://github.com/cno127/o-blockchain/wiki).

## 🧭 Current Status & Open Problems

Honest snapshot (December 2026). All work is on `main`. The audit of August
2026 is at [`doc/SPEC_CONFORMANCE_AUDIT_2026-08.md`](doc/SPEC_CONFORMANCE_AUDIT_2026-08.md);
several of its findings are fixed since, the list below is the current one.

### What works today

Each line is checked by a test that runs in CI, except the one that says
otherwise.

- **Build and tests**: Linux build with CMake; CI builds every pull request and
  runs the unit tests and six O functional tests on a local test network
  (regtest). CI is green when no test fails outside a tracked list of known
  failures (49 of 169 unit-test programs today, about 30 of them for one cause:
  the mainnet genesis block is not mined). A new failure turns it red.
- **O messages have a fixed form**: a user verification, a water price, an
  exchange rate, a validation and an invitation are written and read back the
  same, and signed in the form the node checks.
- **A user can be verified on a test network**: the node accepts identity
  provider keys given at start-up (`-otestidentityprovider`), on test networks
  only; a main network node refuses the option.
- **The measurement flow walks end to end on two nodes**: verification,
  invitation, water price, exchange rate, validation, each signed by a wallet,
  relayed, mined and read by the other node. *This one is checked by the flow
  tests, which are run by hand, not by CI.*
- **A stabilization mint travels in a block**: its amount is the gap between
  the theoretical and the measured rate, as a percentage, times the volume; it
  is carried as extra outputs on the miner's reward transaction; every node
  refuses a block that carries another mint than the one it computes.
- **A water price is a price per liter, whatever the bottle**: the signed
  message carries the container, metric or not (the US and the imperial ounce,
  pint, quart and gallon are separate units); one container of 0.9 to 1.1
  liters is a measurement, and the averages read the price of one liter.
- **The rate between two O currencies** is the ratio of their water prices,
  with no fiat exchange rate.
- **O state follows the chain**: the identity and measurement databases are
  written when a block joins the chain and undone when it leaves; a refused
  block writes nothing; a node that cannot store or undo a block's records
  stops. Dates are judged by the time of the block, never by a node's clock.
- **Network-agreed random draws** (who receives a stabilization payment, who
  endorses) are seeded from block data, so every node draws the same names.
- **Keys can change algorithm**: every O public key carries an algorithm byte,
  and an identity provider's approval needs two signatures, secp256k1 and
  ML-DSA-44 (post-quantum).
- **Layer 2 prototype** (`src/o_layer2/`, node option `-olayer2prototype`,
  refused on mainnet): one shared multi-currency payment state, signed
  operations, payments with conversion as one operation, a batch maker and
  followers that re-run its batches. Test credits only: no link to Layer 1.
- **Basic income and planetary restoration, as arithmetic only**
  (`src/o_basic_income/`, `src/o_restoration/`): the rules of the articles
  written as tested functions. No node code calls them. **No coin is created.**
- **A test environment** (`contrib/o-testenv/`): one script builds the node
  without root, one walks the O flows step by step on 2 to 4 nodes and writes
  a report, one signs user verifications as the identity provider of a test
  network.

### What does not work

The first two keep the measurement loop from running; start there.

- **Nobody is paid for measuring**
  ([#16](https://github.com/cno127/o-blockchain/issues/16)). The rules are
  decided (random draw from the eligible users, payment once validated by
  two invited validators, a third when they disagree). Coded: every block
  carries the invitations it draws from the eligible users, on the miner's
  reward transaction, for a currency that has enough of them (100 on the main
  network, 10 on the test networks), and a block that
  carries others is refused; nobody else invites (an invitation sent by an
  ordinary transaction is not accepted, and no command builds one); an
  invitation serves once and is answered within 24 hours online or 72 hours
  offline; the number a block sends follows the share of invitations
  answered, measured on those whose time to answer is over, less the
  invitations still out. Not coded: no measurement is paid.
- **A measurement counts without being validated**
  ([#19](https://github.com/cno127/o-blockchain/issues/19)): it is stored
  as validated at once and a validator's yes or no is never read. Its
  signature is checked: it must be the invited user's. The validation rule
  is decided and not coded.
- **The volume a mint is sized with is a placeholder**, the same for every
  currency: every amount on Layer 1 is still a single-currency amount, the
  multi-currency output type exists and is not used
  ([#8](https://github.com/cno127/o-blockchain/issues/8)).
- **The size of a mint is computed in floating point**
  ([#6](https://github.com/cno127/o-blockchain/issues/6)).
- **A mint is tested on one node only**: no test with several nodes goes
  through one ([#3](https://github.com/cno127/o-blockchain/issues/3)).
- **Who the real identity providers are is not decided.** A test network has
  its own; a real network has none.

### Open issues (help wanted)

Each one has code pointers and a concrete deliverable. Claim one by commenting.

| Issue | Problem | State |
|-------|---------|-------|
| [#16](https://github.com/cno127/o-blockchain/issues/16) | Invitations and measurement rewards: rules decided, not coded (the mint's carriage is done) | consensus-critical, amounts wait on a decision |
| [#19](https://github.com/cno127/o-blockchain/issues/19) | Measurements stored as validated at once; a validator's answer is not read (the signature is checked) | waits on the validation rule |
| [#6](https://github.com/cno127/o-blockchain/issues/6) | Floating point in the sizing of a mint | consensus-critical, waits on a decision |
| [#5](https://github.com/cno127/o-blockchain/issues/5) | Monetary state: stored per block (done); its hash in the block (to do) | waits on #6 |
| [#3](https://github.com/cno127/o-blockchain/issues/3) | A test with several nodes through a stabilization mint | ready |
| [#8](https://github.com/cno127/o-blockchain/issues/8) | Multi-currency outputs in the live transaction path | blocked |
| [#22](https://github.com/cno127/o-blockchain/issues/22) | Money unit: 100 units per O is decided; every display and range check to audit | ready |
| [#21](https://github.com/cno127/o-blockchain/issues/21) | Currency-exchange commands: `exchangecurrency` always fails; swap or burn and mint is not decided | waits on a decision |
| [#20](https://github.com/cno127/o-blockchain/issues/20) | Mobile REST API: remaining routes | ready |
| [#24](https://github.com/cno127/o-blockchain/issues/24) | CI: shorten the list of known failing tests, add a sanitizer job | **good first issue** |
| [#27](https://github.com/cno127/o-blockchain/issues/27) | Mainnet genesis block not mined (waits until the first users are fixed) | blocked |
| [#9](https://github.com/cno127/o-blockchain/issues/9) | Stratified, objective-driven measurement invitations | ready |
| [#10](https://github.com/cno127/o-blockchain/issues/10) | FX-triangle consistency and per-currency conservation tests | **good first issue** |
| [#11](https://github.com/cno127/o-blockchain/issues/11) | Imputed reference rates for regions that cannot be measured | ready |
| [#12](https://github.com/cno127/o-blockchain/issues/12) | Monetary simulation: does incentive stabilization hold the peg? | **good first issue, no C++ required** |
| [#48](https://github.com/cno127/o-blockchain/issues/48) | Basic income: decisions, steps, open points | design |
| [#52](https://github.com/cno127/o-blockchain/issues/52) | Planetary restoration: decisions, steps, open points | design |

Live list: [open issues](https://github.com/cno127/o-blockchain/issues). The
wiki page [Open Problems](https://github.com/cno127/o-blockchain/wiki/Open-Problems)
gives the detail.

## 🚀 Quick Start

### Build from Source

The recipe CI runs, on Ubuntu 24.04:

```bash
sudo apt-get install -y build-essential cmake ninja-build pkgconf python3 \
    libevent-dev libboost-dev libsqlite3-dev

git clone https://github.com/cno127/o-blockchain.git
cd o-blockchain

cmake -B build -G Ninja -DBUILD_GUI=OFF -DWITH_ZMQ=OFF -DWITH_USDT=OFF \
    -DBUILD_BENCH=OFF -DBUILD_FUZZ_BINARY=OFF -DBUILD_TESTS=ON -DWERROR=OFF
cmake --build build -j "$(nproc)"
```

Without root, or without system Boost: `contrib/o-testenv/build.sh build`
builds the libraries from the repository's own `depends/` folder first.

### Run a local test network (regtest)

```bash
build/bin/bitcoind -regtest -daemon
build/bin/bitcoin-cli -regtest createwallet test
build/bin/bitcoin-cli -regtest generatetoaddress 101 "$(build/bin/bitcoin-cli -regtest getnewaddress)"

# The O currencies the node knows
build/bin/bitcoin-cli -regtest listcurrencies

build/bin/bitcoin-cli -regtest stop
```

The binaries keep their upstream names (`bitcoind`, `bitcoin-cli`).

### Run the tests

```bash
ctest --test-dir build -j "$(nproc)"                       # unit tests
python3 ci/check_unit_test_baseline.py build ci/known_failing_unit_tests.txt
build/test/functional/test_runner.py feature_o_databases.py feature_o_blockchain_sync.py
contrib/o-testenv/run_flow_tests.py --build build          # the O flows, with a report
                                                           # (needs the Python package cryptography, 45 or later)
```

See [INSTALL.md](INSTALL.md) and the wiki
[Testing Guide](https://github.com/cno127/o-blockchain/wiki/Testing-Guide).

## 📊 How It Works

1. **Water-price measurement & rate setting**: users and bots measure bottled
   water prices (one container of 0.9–1.1 L, brought to the price of one
   liter) in local fiat currencies, with URL or
   photo+GPS proof, validated by humans. The statistical average of accepted
   measurements sets each O currency's value; cross-currency rates derive from
   those values.
2. **Stability monitoring**: observed market exchange rates are compared with
   the theoretical (water-price) rates to classify each currency as stable or
   unstable.
3. **Stabilization**: deviations trigger minting to users of stable
   currencies, creating economic pressure back toward the peg. The amount is
   the gap, as a percentage, times the volume of the offending currency.
   Whether a burn path exists is an open design question
   ([#6](https://github.com/cno127/o-blockchain/issues/6)). What is coded:
   [Stabilization: what is coded](https://github.com/cno127/o-blockchain/wiki/Stabilization-Implementation).
4. **Proof of personhood**: one person = one identity, enforced through
   endorsement-based user verification supporting several methods (government
   ID, video call, document review, biometrics, third-party KYC such as
   BrightID).
5. **Universal Basic Income and planetary restoration** are long-term goals
   that depend on the above being proven correct. Their rules exist as tested
   arithmetic only (see the wiki pages
   [Basic Income](https://github.com/cno127/o-blockchain/wiki/Basic-Income-Implementation) and
   [Planetary Restoration](https://github.com/cno127/o-blockchain/wiki/Planetary-Restoration-Implementation));
   nothing in the node calls them.

This list is the design. What the code does of it today is in
[Current Status](#-current-status--open-problems).

### Technical Stack

- **Base**: a fork of Bitcoin Core (C++); the binaries keep their upstream names
- **Consensus**: hybrid PoW / PoB (proof-of-personhood-weighted), under
  active design
- **Model**: multi-currency UTXO by design; on Layer 1 today every amount is
  still a single-currency amount
  ([#8](https://github.com/cno127/o-blockchain/issues/8))
- **Money unit**: 100 units per O (two decimal places), in every O currency
- **Layer 2**: a prototype of one shared account-based payment state for all
  currencies (test credits only)
- **Identity**: endorsement-based proof of personhood with pluggable
  verification methods (government ID, video call, document review,
  biometrics, third-party KYC incl. BrightID)
- **Volume accounting**: L1 on-chain output value per currency only — no
  L2-reported volume in any consensus formula (decided; see
  [#7](https://github.com/cno127/o-blockchain/issues/7))

## 📚 Documentation

- **[GitHub Wiki](https://github.com/cno127/o-blockchain/wiki)** — architecture,
  measurement system, transaction types, stabilization, currency coverage,
  testing guide, RPC reference
- **[Spec-conformance audit (2026-08)](doc/SPEC_CONFORMANCE_AUDIT_2026-08.md)** —
  what the code did against what the spec says, with file:line evidence, as of
  August 2026
- **[Test environment](contrib/o-testenv/README.md)** — build without root and
  walk the O flows on a local network
- **[O article series](https://o.international/articles/)** — the design
  rationale and economic model, including why correctness comes before
  throughput

## 🤝 Contributing

We welcome contributions from everyone — C++ engineers, testers, economists,
data scientists, translators, and technical writers.

**Best starting points:**

1. Pick an [open problem](https://github.com/cno127/o-blockchain/issues) —
   each has file:line pointers and a concrete deliverable; claim it by
   commenting
2. No C++? Issue [#12](https://github.com/cno127/o-blockchain/issues/12)
   (monetary simulation) needs modeling skills, not systems programming
3. Improve the wiki or add tests (regtest guide in the
   [Testing Guide](https://github.com/cno127/o-blockchain/wiki/Testing-Guide))

```bash
# Fork, branch, commit, PR
git clone https://github.com/YOUR_USERNAME/o-blockchain.git
cd o-blockchain
git checkout -b feature/your-feature-name
# ... make changes ...
git push origin feature/your-feature-name
```

CI runs automatically on every pull request (Linux build + unit tests + O
functional tests) — check the Actions tab before requesting review. See [CONTRIBUTING.md](CONTRIBUTING.md) for guidelines.

## 📞 Community

- **📚 Wiki**: [Documentation](https://github.com/cno127/o-blockchain/wiki)
- **🐙 GitHub**: [Issues](https://github.com/cno127/o-blockchain/issues) & [Discussions](https://github.com/cno127/o-blockchain/discussions)
- **🌍 Website**: [o.international](https://o.international)
- **💼 LinkedIn**: [O International](https://www.linkedin.com/company/o-international)
- **📺 YouTube**: [O International Channel](https://www.youtube.com/@OInternational)

## ❓ FAQ

**Q: Why water price as the peg?**
A: Water is a universal basic need with consistent relative value globally.
Each O currency targets 1 O = 1 liter of bottled water in its local market;
exchange rates between O currencies derive from water-price ratios. Whether
the incentive mechanism actually holds this peg is an open research question
we are actively trying to answer
([#12](https://github.com/cno127/o-blockchain/issues/12)).

**Q: Why 142 currencies instead of one?**
A: Price levels differ by country. Each O currency targets the water price in
its own market, so O currencies have different values from each other. O_ONLY
is a universal currency exchanging 1:1 with all O currencies while keeping the
water-price peg through measurement and stabilization.

**Q: What about Universal Basic Income?**
A: A long-term goal, not a current feature. The rules of the article series
(monthly payment in the birth currency, 420 O under 18 and 700 O from 18 as
constants for now, a balance locked until 18 and released between 18 and 40)
are written as tested arithmetic. No node code calls it and no coin is
created: it needs the consensus layer to be proven correct first, and a
decision on who the identity providers of a real network are.

**Q: Is unlimited supply inflationary?**
A: The design intends value to track water (a constant need) rather than
scarcity, with stabilization minting counteracting drift. Whether that holds
in practice is exactly what the monetary simulation work
([#12](https://github.com/cno127/o-blockchain/issues/12)) is meant to test.

**Q: How do you prevent fake accounts?**
A: Proof of personhood: one person = one identity. Several verification
methods are accepted — government ID, video call, document review,
biometrics, and third-party KYC providers such as BrightID (decentralized
social-graph verification).

More on the [Wiki FAQ](https://github.com/cno127/o-blockchain/wiki/FAQ).

## 📄 License

MIT — see [COPYING](COPYING).

## 🙏 Acknowledgments

- **Bitcoin Core** for the foundation
- **BrightID** and other identity providers for proof of personhood
- **Contributors** — including the ones we hope this README brings in

---

*An honest prototype exploring money anchored to human needs. If the open
problems above look interesting, we'd love your help.* 🌍
