#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""O flow test 4: currencies, exchange rates and stabilization across three nodes.

Stabilization is a rule every node must compute the same way: who is unstable,
what is minted, to whom. The test never judges the economics. It checks that the
nodes agree with each other at every stage, and that a node which was told
something locally (a command, with no transaction) does not start to disagree
with the others about blocks.
"""
from test_framework.test_framework import BitcoinTestFramework
from o_flow import NO_DOC_CHECK, Flow, answer, expect, o_state, same_answer_on_all, same_on_all

CURRENCIES = ("OUSD", "OEUR", "OJPY", "OMXN")


class OFlowStabilization(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 3
        self.setup_clean_chain = True
        self.extra_args = [NO_DOC_CHECK] * self.num_nodes

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def run_test(self):
        flow = Flow(self, "feature_o_flow_stabilization")
        n = self.nodes
        self.generatetoaddress(n[0], 101, n[0].getnewaddress())

        def currencies():
            listing = same_on_all(n, lambda x: x.listcurrencies())
            symbols = [c["symbol"] for c in listing["currencies"]]
            flow.fact("currencies_total", listing["total"])
            for c in CURRENCIES:
                expect(c in symbols, f"{c} is not in the currency list")
            decimals = {c["symbol"]: c["decimals"] for c in listing["currencies"] if c["symbol"] in CURRENCIES}
            flow.fact("decimals", decimals)
            return f"{listing['total']} currencies, same list on all nodes"
        flow.check("CUR-01", "every node lists the same currencies", currencies)

        def stability_status():
            out = {}
            for c in CURRENCIES:
                out[c] = same_answer_on_all(n, lambda x, c=c: x.getstabilitystatus(c))
            flow.fact("stability_status", out)
            return {c: (v["status"] if isinstance(v, dict) else v) for c, v in out.items()}
        flow.check("STA-01", "every node gives the same stability status for four currencies", stability_status)

        def rates_agree():
            out = {}
            for c in CURRENCIES:
                out[c] = same_answer_on_all(n, lambda x, c=c: x.getexchangeratestatus(c, c[1:]))
            flow.fact("exchange_rate_status_before_init", out)
            return "same on all nodes"
        flow.check("XR-10", "every node gives the same exchange-rate status", rates_agree)

        def consensus_hash_per_block():
            self.generate(n[1], 50)
            checked = 0
            for height in range(n[0].getblockcount() - 9, n[0].getblockcount() + 1):
                block = n[0].getblockhash(height)
                same_on_all(n, lambda x, b=block: x.getstabilizationconsensushash(b)["consensus_hash"])
                verdicts = [x.validatestabilizationblock(block) for x in n]
                expect(all(v["valid"] for v in verdicts), f"block {height} judged invalid by a node: {verdicts}")
                checked += 1
            return f"{checked} blocks: same stabilization hash and all valid on every node"
        flow.check("STA-02", "the last 10 blocks have the same stabilization hash on every node", consensus_hash_per_block)

        flow.check("STA-03", "every node reports the same O state before any local command",
                   lambda: same_on_all(n, o_state))

        def state_commands_are_gone():
            # The three commands that wrote monetary state on one node only were removed
            # (decision recorded on issue #5). Each must answer "Method not found" on every node.
            gone = {}
            for name, args in (("initializeexchangerates", []), ("updatecoinsupply", ["OUSD", "1000000"]),
                               ("updateusercount", ["OUSD", 5000])):
                for x in n:
                    reply = answer(lambda x=x, name=name, args=args: getattr(x, name)(*args))
                    expect(isinstance(reply, str) and "Method not found" in reply,
                           f"'{name}' still answers on a node: {reply}")
                gone[name] = "Method not found"
            flow.fact("removed_commands", gone)
            # Twin check: a command that was kept still answers, so the check above cannot pass on a dead node.
            expect(isinstance(n[0].getfullyreadycurrencies(), (list, dict)), "'getfullyreadycurrencies' no longer answers")
            return "the three commands are absent on every node, a kept command answers"
        flow.check("LOC-10", "the commands that wrote monetary state on one node only are gone on every node",
                   state_commands_are_gone)

        def still_agree():
            blocks = self.generate(n[0], 8)
            self.sync_all()
            expect(same_on_all(n, lambda x: x.getbestblockhash()) == blocks[-1], "the nodes do not share the same tip")
            for c in CURRENCIES:
                same_answer_on_all(n, lambda x, c=c: x.getexchangeratestatus(c, c[1:]))
                same_answer_on_all(n, lambda x, c=c: x.getstabilitystatus(c))
                same_answer_on_all(n, lambda x, c=c: x.getreadinessstatus(c))
            same_answer_on_all(n, lambda x: x.getfullyreadycurrencies())
            same_on_all(n, o_state)
            return "8 more blocks: same tip, rates, stability and readiness on every node"
        flow.check("LOC-11", "with no hand-written state, all nodes agree on blocks, rates and status",
                   still_agree)

        def window():
            # Mine 150 blocks, past the 144-block stabilization window, and check that the two
            # other nodes accept every block.
            self.generate(n[0], 150)
            tip = same_on_all(n, lambda x: x.getbestblockhash())
            same_on_all(n, lambda x: x.gettxoutsetinfo()["hash_serialized_3"])
            unstable = [x.getunstablecurrencies() for x in n]
            flow.fact("unstable_currencies_per_node", unstable)
            stats = [x.getstabilizationstats() for x in n]
            flow.fact("stabilization_stats_per_node", stats)
            coinbase = n[0].getblock(tip, 2)["tx"]
            flow.fact("transactions_in_last_block", len(coinbase))
            return f"150 blocks accepted by all nodes, height {n[0].getblockcount()}"
        flow.check("STA-04", "150 blocks past the stabilization window are accepted by every node", window)

        def created():
            out = {}
            for c in CURRENCIES:
                out[c] = same_answer_on_all(n, lambda x, c=c: x.gettotalcoinscreated(c))
            return out
        flow.check("STA-05", "every node reports the same coins created by stabilization", created, needs=["STA-04"])

        flow.check("STA-06", "every node reports the same O state at the end", lambda: same_on_all(n, o_state),
                   needs=["STA-04"])

        def rollback():
            tip = n[2].getbestblockhash()
            before = o_state(n[2])
            target = n[2].getblockhash(n[2].getblockcount() - 150)
            n[2].invalidateblock(target)
            n[2].reconsiderblock(target)
            self.wait_until(lambda: n[2].getbestblockhash() == tip, timeout=120)
            expect(o_state(n[2]) == before, "O state differs after rolling 151 blocks back and forward")
            return "151 blocks rolled back and forward, same O state"
        flow.check("STA-07", "a node rolls back across the whole stabilization window and returns to the same state",
                   rollback, needs=["STA-04"])
        flow.finish()


if __name__ == '__main__':
    OFlowStabilization(__file__).main()
