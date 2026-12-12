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

        def init_rates_one_node():
            r = n[0].initializeexchangerates()
            flow.fact("initializeexchangerates", {k: r[k] for k in ("initialized_count", "status") if k in r})
            self.generate(n[0], 3)
            for c in CURRENCIES:
                same_answer_on_all(n, lambda x, c=c: x.getexchangeratestatus(c, c[1:]))
            same_on_all(n, o_state)
            return "nodes still agree on exchange rates and O state"
        flow.check("LOC-10", "after 'initializeexchangerates' on one node, all nodes still agree on the rates",
                   init_rates_one_node)

        def local_supply_and_users():
            flow.fact("updatecoinsupply_answer", answer(lambda: n[0].updatecoinsupply("OUSD", "1000000")))
            flow.fact("updateusercount_answer", answer(lambda: n[0].updateusercount("OUSD", 5000)))
            blocks = self.generate(n[0], 5)
            self.sync_all()
            expect(same_on_all(n, lambda x: x.getbestblockhash()) == blocks[-1],
                   "the other nodes did not accept the blocks mined by the node that was told a supply and a user count")
            for c in CURRENCIES:
                same_answer_on_all(n, lambda x, c=c: x.getstabilitystatus(c))
                same_answer_on_all(n, lambda x, c=c: x.getreadinessstatus(c))
            same_answer_on_all(n, lambda x: x.getfullyreadycurrencies())
            return "blocks accepted everywhere and same stability status"
        flow.check("LOC-11", "after 'updatecoinsupply' and 'updateusercount' on one node, all nodes agree on blocks and status",
                   local_supply_and_users)

        def window():
            # 144 blocks of instability trigger a mint. Mine 150 on the node that holds the local values
            # and check that the two other nodes accept every block.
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
