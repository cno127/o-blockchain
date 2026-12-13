#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""O flow test 2: the O command surface.

Which O commands the node really offers, whether each prints its help, and
whether each answers a call with a result or a clean error. A node that stops,
or an "Internal bug detected" answer, is a failure.
"""
import glob
import os
import re

from test_framework.authproxy import JSONRPCException
from test_framework.test_framework import BitcoinTestFramework
from o_flow import NO_DOC_CHECK, Flow, expect

# Sample arguments by argument name. Commands are called with these in order.
SAMPLE = {
    "currency": "USD", "currency_code": "USD", "o_currency": "OUSD", "fiat_currency": "USD",
    "from_currency": "OUSD", "to_currency": "OEUR", "from_o_currency": "OUSD", "to_o_currency": "OEUR",
    "type": "water", "country_code": "USA", "days": 7, "height": 100, "date": "2026-01-01",
    "start_date": "2026-01-01", "end_date": "2026-01-02", "symbol_or_id": "OUSD", "category": "all",
    "pubkey_hash": "00" * 20, "amount": 1, "proposed_rate": 1.0, "start_height": 1, "end_height": 100,
    "user_address": "", "limit": 10, "offset": 0, "publickey": "02" + "11" * 32,
}
# Commands that change state or need a wallet: exercised by the other flow tests, only "help" here.
WRITERS = re.compile(r"^(submit|create|register|update|initialize|exchangecurrency|recalculate|calculate|"
                     r"checkandcreate|monitor|trigger|replace|convert|verify)")


class OFlowRpcSurface(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        # node 0 answers as a normal node does; node 1 keeps the framework's strict check of each result
        # against the command's own documentation (-rpcdoccheck=1), used by RPC-07 only.
        self.extra_args = [NO_DOC_CHECK, []]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def commands_in_source(self):
        src = os.path.join(self.config["environment"]["SRCDIR"], "src", "rpc")
        found = {}
        for path in sorted(glob.glob(os.path.join(src, "o_*.cpp"))):
            text = open(path, encoding="utf-8", errors="replace").read()
            for m in re.finditer(r'RPCHelpMan\{\s*"([a-z_0-9]+)"', text):
                chunk = text[m.end():m.end() + 6000]
                end = chunk.find("RPCResult")
                chunk = chunk[:end if end > 0 else 3000]
                args = re.findall(r'\{"([a-z_0-9]+)",\s*RPCArg::Type::([A-Z_]+),\s*RPCArg::(Optional::NO)?', chunk)
                found[m.group(1)] = dict(file=os.path.basename(path), args=[(a, t, bool(req)) for a, t, req in args])
        return found

    def sample_args(self, name, source, node):
        if name in ("getstabilizationconsensushash", "validatestabilizationblock"):
            return [node.getbestblockhash()]
        args = []
        for arg, _, required in source[name]["args"]:
            if not required:
                break
            if arg not in SAMPLE:
                return None
            args.append(SAMPLE[arg])
        return args

    def run_test(self):
        flow = Flow(self, "feature_o_flow_rpc_surface")
        node, strict = self.nodes
        self.generate(node, 110)
        source = self.commands_in_source()
        flow.fact("o_commands_in_source", len(source))

        registered, missing = [], []
        help_text = {}
        for name in sorted(source):
            try:
                help_text[name] = node.help(name)
            except JSONRPCException as e:
                help_text[name] = str(e)
            (missing if "unknown command" in help_text[name] else registered).append(name)
        flow.fact("registered", len(registered))
        flow.fact("in_source_but_not_offered_by_the_node", missing)

        def all_registered():
            expect(not missing, f"{len(missing)} commands exist in the source but the node does not offer them: "
                   + " ".join(missing))
            return f"{len(registered)} commands offered"
        flow.check("RPC-01", "every O command written in the source is offered by the node", all_registered)

        def help_renders():
            bad = []
            for name in registered:
                text = help_text[name]
                if "Internal bug detected" in text:
                    bad.append(name + " (internal bug: " + text.split("Internal bug detected:")[1].split("\n")[0].strip()[:50] + ")")
                elif not text.strip():
                    bad.append(name + " (empty)")
            flow.fact("help_broken_for", bad)
            expect(not bad, f"help fails for {len(bad)} of {len(registered)} commands, first: {bad[:4]}")
            return f"help prints for all {len(registered)} commands"
        flow.check("RPC-02", "'help <command>' prints for every offered O command", help_renders)

        def wrong_arguments():
            bad = []
            for name in registered:
                if not any(req for _, _, req in source[name]["args"]):
                    continue   # no required argument: nothing to leave out
                try:
                    getattr(node, name)()
                    bad.append(name + " (accepted a call with its required arguments missing)")
                except JSONRPCException as e:
                    if "Internal bug" in str(e):
                        bad.append(name + " (internal bug)")
            flow.fact("missing_argument_call_broken_for", bad)
            expect(not bad, f"{len(bad)} commands mishandle a call without arguments, first: {bad[:4]}")
            return "every command refuses missing arguments with a usage message"
        flow.check("RPC-03", "a call with missing arguments gets a usage message, not an internal error",
                   wrong_arguments)

        def readers_answer():
            results, bad = {}, []
            for name in registered:
                if WRITERS.match(name):
                    continue
                args = self.sample_args(name, source, node)
                if args is None:
                    results[name] = "skipped: no sample argument"
                    continue
                try:
                    getattr(node, name)(*args)
                    results[name] = "result"
                except JSONRPCException as e:
                    msg = str(e)
                    results[name] = "error: " + msg[:90]
                    if "Internal bug" in msg:
                        bad.append(name + " (internal bug)")
                except Exception as e:  # noqa: BLE001 - connection lost means the node died
                    bad.append(f"{name} ({type(e).__name__}: node unreachable)")
                    break
            flow.fact("read_commands", results)
            flow.fact("read_commands_with_a_result", sum(1 for v in results.values() if v == "result"))
            flow.fact("read_commands_with_a_clean_error", sum(1 for v in results.values() if v.startswith("error")))
            expect(not bad, f"{len(bad)} read commands broke: {bad[:5]}")
            return f"{len(results)} read commands answered"
        flow.check("RPC-04", "every read command answers with a result or a clean error", readers_answer)

        def documented_shape():
            bad = []
            for name in registered:
                if WRITERS.match(name):
                    continue
                args = self.sample_args(name, source, strict)
                if args is None:
                    continue
                try:
                    getattr(strict, name)(*args)
                except JSONRPCException as e:
                    if "returned incorrect type" in str(e):
                        bad.append(name)
            flow.fact("result_differs_from_its_documentation", bad)
            expect(not bad, f"{len(bad)} read commands return something else than their documentation says: {bad[:6]}")
            return "every read command returns what its documentation says"
        flow.check("RPC-07", "each read command's result matches its own documentation (strict mode of the test framework)",
                   documented_shape)

        def alive():
            height = node.getblockcount()
            self.generate(node, 1)
            expect(node.getblockcount() == height + 1, "the node no longer mines")
            return f"node alive at height {height + 1}"
        flow.check("RPC-05", "the node is still running and mining after all those calls", alive)

        def wallet_context():
            # The four 'submit...tx' commands need a wallet. A node with one wallet loaded should serve
            # them on its plain address, the way it serves 'sendtoaddress'.
            try:
                node.submitwaterpricetx("USD", "1500000", "ab" * 32, "url", "https://example.org/water-1l")
            except JSONRPCException as e:
                expect("Wallet context not found" not in str(e),
                       "'submitwaterpricetx' answers 'Wallet context not found' on the node's plain address; "
                       "it only works on the /wallet/<name> address")
            return "served on the plain address"
        flow.check("RPC-06", "the O transaction commands find the wallet on the node's plain address",
                   wallet_context)

        def node_commands_on_wallet_address():
            wallet = node.get_wallet_rpc(self.default_wallet_name)
            bad = []
            for name in ("getblockcount", "getrawmempool", "getbestblockhash"):
                try:
                    getattr(wallet, name)()
                except JSONRPCException as e:
                    bad.append(f"{name}: {str(e)[:50]}")
            expect(not bad, "node commands fail on the wallet address /wallet/<name>: " + "; ".join(bad))
            return "node commands answer on the wallet address"
        flow.check("RPC-08", "node commands (getblockcount, getrawmempool) answer on the wallet address, as in Bitcoin Core",
                   node_commands_on_wallet_address)
        flow.finish()


if __name__ == '__main__':
    OFlowRpcSurface(__file__).main()
