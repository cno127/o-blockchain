#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Run the O logic-and-flow tests against a built node and write one report.

    contrib/o-testenv/run_flow_tests.py --build <build dir> [--out <dir>] [test ...]

Each test starts its own private regtest network (2 to 4 nodes on this machine),
so nothing here touches a real network. Exit status: 0 when no check failed
outside test/functional/o_flow_known_issues.json, 1 otherwise.
"""
import argparse
import datetime
import json
import os
import subprocess
import sys
import tempfile

TESTS = ["feature_o_databases.py", "feature_o_blockchain_sync.py", "feature_o_flow_network.py",
         "feature_o_flow_rpc_surface.py", "feature_o_flow_measurement.py", "feature_o_flow_stabilization.py",
         "feature_o_flow_volume.py"]


def main():
    here = os.path.dirname(os.path.realpath(__file__))
    repo = os.path.realpath(os.path.join(here, "..", ".."))
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", required=True, help="CMake build directory holding bin/bitcoind and test/config.ini")
    ap.add_argument("--out", default=None, help="report directory (default: <build>/o_flow_reports/<time>)")
    ap.add_argument("--timeout", type=int, default=1500, help="seconds allowed per test")
    ap.add_argument("tests", nargs="*", default=TESTS)
    args = ap.parse_args()

    build = os.path.realpath(args.build)
    config = os.path.join(build, "test", "config.ini")
    if not os.path.exists(os.path.join(build, "bin", "bitcoind")) or not os.path.exists(config):
        sys.exit(f"no built node under {build} (bin/bitcoind and test/config.ini are needed)")
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    out = os.path.realpath(args.out or os.path.join(build, "o_flow_reports", stamp))
    os.makedirs(out, exist_ok=True)
    commit = subprocess.run(["git", "-C", repo, "rev-parse", "--short", "HEAD"], capture_output=True, text=True).stdout.strip()
    branch = subprocess.run(["git", "-C", repo, "rev-parse", "--abbrev-ref", "HEAD"], capture_output=True, text=True).stdout.strip()
    version = subprocess.run([os.path.join(build, "bin", "bitcoind"), "--version"], capture_output=True, text=True).stdout.splitlines()[0]

    results = []
    for test in args.tests:
        name = test[:-3] if test.endswith(".py") else test
        log = os.path.join(out, name + ".log")
        tmp = tempfile.mkdtemp(prefix=name + "_")
        os.rmdir(tmp)   # the framework wants to create it
        env = dict(os.environ, O_FLOW_REPORT_DIR=out)
        cmd = [sys.executable, os.path.join(repo, "test", "functional", name + ".py"), "--configfile=" + config, "--tmpdir=" + tmp]
        print(f"running {name} ...", flush=True)
        try:
            with open(log, "w") as f:
                code = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, env=env, timeout=args.timeout).returncode
        except subprocess.TimeoutExpired:
            code = "timeout"
        report = None
        path = os.path.join(out, name + ".json")
        if os.path.exists(path):
            report = json.load(open(path, encoding="utf-8"))
        results.append(dict(name=name, exit=code, report=report, log=log))
        counts = report["counts"] if report else {}
        print(f"  exit {code}  {counts}", flush=True)

    lines = [f"# O flow test report", "", f"- Run: {stamp}", f"- Source: branch `{branch}` at `{commit}`", f"- Node: {version}",
             f"- Network: private regtest nodes on one machine, started and stopped by each test", ""]
    lines += ["| Test | Exit | Pass | Fail (known) | Fail (new) | Blocked |", "|---|---|---:|---:|---:|---:|"]
    worst = 0
    for r in results:
        rep = r["report"]
        if rep:
            c = rep["counts"]
            lines.append(f"| {r['name']} | {r['exit']} | {c['PASS']} | {len(rep['known_failures'])} | {len(rep['new_failures'])} | {c['BLOCKED']} |")
            if rep["new_failures"]:
                worst = 1
        else:
            lines.append(f"| {r['name']} | {r['exit']} | no step report | | | |")
        if r["exit"] != 0:
            worst = 1
    for r in results:
        rep = r["report"]
        if not rep:
            continue
        lines += ["", f"## {r['name']}", "", "| Step | Result | What it checks | Detail |", "|---|---|---|---|"]
        for c in rep["checks"]:
            mark = c["status"]
            if c["status"] == "FAIL" and c["id"] in rep.get("known_issues", {}):
                mark = "FAIL (known: " + rep["known_issues"][c["id"]] + ")"
            detail = c["detail"].replace("|", "\\|").replace("\n", " ")
            lines.append(f"| {c['id']} | {mark} | {c['title']} | {detail[:400]} |")
        if rep.get("known_now_passing"):
            lines += ["", "Known issues that now pass: " + ", ".join(rep["known_now_passing"])]
        if rep.get("facts"):
            lines += ["", "Observations (not judged):", ""]
            for k, v in rep["facts"].items():
                text = v if isinstance(v, str) else json.dumps(v, default=str)
                lines.append(f"- `{k}`: {text[:700]}")
    with open(os.path.join(out, "REPORT.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("report:", os.path.join(out, "REPORT.md"))
    sys.exit(worst)


if __name__ == "__main__":
    main()
