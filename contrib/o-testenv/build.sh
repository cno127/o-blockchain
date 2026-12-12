#!/usr/bin/env bash
# Build the O node for the flow tests on a machine without root and without system Boost:
# the libraries come from the repository's own depends/ folder.
#
#   contrib/o-testenv/build.sh [build dir]        (default: ../build next to the checkout)
#
# Needs on PATH: gcc/g++, make, curl, patch, pkg-config, python3, cmake (>= 3.22) and ninja.
# cmake and ninja can be installed without root with:  uv tool install cmake && uv tool install ninja
# First run: about 3 minutes for the libraries, then about 12 minutes for the node on 4 cores.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
build="${1:-$repo/../build}"
jobs="${JOBS:-$(nproc)}"
host="$("$repo/depends/config.guess")"

echo "== libraries (Boost, libevent, SQLite) into depends/$host"
make -C "$repo/depends" -j"$jobs" NO_QT=1 NO_QR=1 NO_ZMQ=1 NO_USDT=1 > "$repo/../depends.log" 2>&1 \
  || { tail -30 "$repo/../depends.log"; exit 1; }

echo "== configure into $build"
cmake -S "$repo" -B "$build" -G Ninja --toolchain "$repo/depends/$host/toolchain.cmake" \
  -DBUILD_GUI=OFF -DWITH_ZMQ=OFF -DBUILD_BENCH=OFF -DBUILD_FUZZ_BINARY=OFF \
  -DBUILD_TESTS="${BUILD_TESTS:-OFF}" -DCMAKE_BUILD_TYPE=RelWithDebInfo > "$build.configure.log" 2>&1 \
  || { tail -30 "$build.configure.log"; exit 1; }

echo "== build bitcoind and bitcoin-cli with $jobs jobs"
cmake --build "$build" -j"$jobs" --target bitcoind bitcoin-cli
"$build/bin/bitcoind" --version | head -1
echo "== done. Run the flow tests with:"
echo "   $here/run_flow_tests.py --build $build"
