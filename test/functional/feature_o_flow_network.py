#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""O flow test 1: a four-node network.

Blocks, payments, a node restart, a network split with a reorganisation and a
block rollback. After each stage every node must report the same chain and the
same O state.
"""
from decimal import Decimal

from test_framework.test_framework import BitcoinTestFramework
from o_flow import NO_DOC_CHECK, Flow, expect, o_state, same_on_all


class OFlowNetwork(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 4
        self.setup_clean_chain = True
        self.extra_args = [NO_DOC_CHECK] * self.num_nodes

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def run_test(self):
        flow = Flow(self, "feature_o_flow_network")
        n = self.nodes
        addr = [node.getnewaddress() for node in n]

        def first_blocks():
            self.generatetoaddress(n[0], 101, addr[0])
            return same_on_all(n, lambda x: x.getbestblockhash())
        flow.check("NET-01", "101 blocks mined on node 0 reach all four nodes", first_blocks)

        def coinbase():
            block = n[0].getblock(n[0].getblockhash(1), 2)
            outs = [(str(o["value"]), o["scriptPubKey"].get("type")) for o in block["tx"][0]["vout"]]
            flow.fact("regtest_coinbase_outputs_block_1", outs)
            expect(n[0].getbalance() > 0, "node 0 has no spendable reward after 101 blocks")
            return outs
        flow.check("NET-02", "block reward is paid and spendable", coinbase, needs=["NET-01"])

        def payment():
            txid = n[0].sendtoaddress(addr[1], Decimal("10"))
            self.sync_mempools()
            for i, node in enumerate(n):
                expect(txid in node.getrawmempool(), f"payment not in the mempool of node {i}")
            self.generate(n[2], 1)
            expect(n[1].getbalance() == Decimal("10"), f"node 1 balance is {n[1].getbalance()}, expected 10")
            return txid
        flow.check("NET-03", "a payment relays to every node and confirms in a block mined by another node",
                   payment, needs=["NET-01"])

        flow.check("NET-04", "every node reports the same O state", lambda: same_on_all(n, o_state),
                   needs=["NET-01"])

        def restart():
            before = o_state(n[3])
            tip = n[3].getbestblockhash()
            self.restart_node(3)
            self.connect_nodes(2, 3)   # the framework's line topology 0-1-2-3, so a later split is a real split
            self.sync_all()
            expect(n[3].getbestblockhash() == tip, "node 3 lost its tip over a restart")
            expect(o_state(n[3]) == before, "node 3 reports a different O state after a restart")
            return "same tip and same O state after restart"
        flow.check("NET-05", "a node keeps its chain and O state over a restart", restart, needs=["NET-04"])

        def invite_heights():
            # The miner tries to create invitations every 10th block. Cross several of them.
            self.generate(n[1], 30)
            return same_on_all(n, o_state)
        flow.check("NET-06", "30 more blocks (three invitation heights): same O state on every node",
                   invite_heights, needs=["NET-04"])

        def reorg():
            self.split_network()               # {0,1} and {2,3}
            self.generate(n[0], 3, sync_fun=lambda: self.sync_blocks(n[:2]))
            n[2].sendtoaddress(addr[3], Decimal("1")) if n[2].getbalance() > 1 else None
            self.generate(n[2], 6, sync_fun=lambda: self.sync_blocks(n[2:]))
            short_tip, long_tip = n[0].getbestblockhash(), n[2].getbestblockhash()
            expect(short_tip != long_tip, "the two halves did not diverge")
            self.join_network()
            self.sync_blocks()
            tip = same_on_all(n, lambda x: x.getbestblockhash())
            expect(tip == long_tip, "the network did not converge on the longer chain")
            return f"all nodes on {tip[:16]}..., 3 blocks replaced on nodes 0 and 1"
        flow.check("NET-07", "after a split, the shorter side reorganises onto the longer chain", reorg,
                   needs=["NET-01"])

        flow.check("NET-08", "same O state on every node after the reorganisation",
                   lambda: same_on_all(n, o_state), needs=["NET-07"])

        def rollback():
            height = n[0].getblockcount()
            tip = n[0].getbestblockhash()
            before = o_state(n[0])
            target = n[0].getblockhash(height - 20)
            n[0].invalidateblock(target)
            expect(n[0].getblockcount() == height - 21, f"rollback stopped at {n[0].getblockcount()}")
            n[0].reconsiderblock(target)
            self.wait_until(lambda: n[0].getbestblockhash() == tip, timeout=60)
            expect(o_state(n[0]) == before, "O state differs after rolling 21 blocks back and forward")
            return "21 blocks disconnected and reconnected, same tip and same O state"
        flow.check("NET-09", "a node can roll 21 blocks back and forward (block disconnect path)", rollback,
                   needs=["NET-06"])

        def stabilization_window():
            # Stabilization looks at 144 blocks of instability. Go well past it.
            self.generate(n[3], 160)
            height = same_on_all(n, lambda x: x.getblockcount())
            same_on_all(n, lambda x: x.getbestblockhash())
            same_on_all(n, lambda x: x.gettxoutsetinfo()["hash_serialized_3"])
            flow.fact("final_height", height)
            return f"height {height}, same tip and same coin set on all nodes"
        flow.check("NET-10", "160 more blocks (past the 144-block stabilization window): same chain and coin set",
                   stabilization_window, needs=["NET-01"])

        flow.check("NET-11", "same O state on every node at the end", lambda: same_on_all(n, o_state),
                   needs=["NET-10"])
        flow.finish()


if __name__ == '__main__':
    OFlowNetwork(__file__).main()
