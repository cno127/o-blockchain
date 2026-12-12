# Building O Blockchain

O Blockchain is a fork of Bitcoin Core and builds the same way. The binaries
keep their upstream names (`bitcoind`, `bitcoin-cli`, `test_bitcoin`).

This is a research prototype: there is no network to join and nothing here has
value. What you build is a node for a local test network (regtest).

## Linux (the recipe CI runs, Ubuntu 24.04)

```bash
sudo apt-get install -y build-essential cmake ninja-build pkgconf python3 \
    libevent-dev libboost-dev libsqlite3-dev

cmake -B build -G Ninja -DBUILD_GUI=OFF -DWITH_ZMQ=OFF -DWITH_USDT=OFF \
    -DBUILD_BENCH=OFF -DBUILD_FUZZ_BINARY=OFF -DBUILD_TESTS=ON -DWERROR=OFF
cmake --build build -j "$(nproc)"
```

The binaries are in `build/bin/`. A first build takes about 15 minutes on 4 cores.

## Linux without root, or without system Boost

```bash
contrib/o-testenv/build.sh build                  # node and client, into ./build
BUILD_TESTS=ON contrib/o-testenv/build.sh build   # same, with the tests configured
cmake --build build -j "$(nproc)"                 # then build the test programs
```

The script builds Boost, libevent and SQLite from the repository's own
`depends/` folder, then the node. It needs `gcc`/`g++`, `make`, `curl`, `patch`,
`pkg-config`, `python3`, `cmake` (3.22 or later) and `ninja` on the PATH; the
last two install without root with `uv tool install cmake` and
`uv tool install ninja`. See [contrib/o-testenv/README.md](contrib/o-testenv/README.md).

## Other platforms

macOS, Windows and the BSDs are not built by this project's CI and are not
tested. The upstream instructions are in `doc/build-*.md`; expect to fix things.

## After the build

- Run a local network and the tests: see the [README](README.md#-quick-start).
- What the tests cover and how to read their results: the wiki
  [Testing Guide](https://github.com/cno127/o-blockchain/wiki/Testing-Guide).
