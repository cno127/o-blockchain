#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""O flow test 5: volume.

Many payments and many O data transactions through three nodes, to check that
the nodes still agree when blocks are full of activity. The counts are set by
O_FLOW_PAYMENTS (default 600) and O_FLOW_OTX (default 60).

This is a correctness test under volume. The durations it prints depend on the
machine and are not a performance figure.
"""
import json
import os
import time
from decimal import Decimal

from test_framework import o_identity_provider
from test_framework.test_framework import BitcoinTestFramework
from o_flow import NO_DOC_CHECK, Flow, block_invitations, expect, invitation_tx_hex, o_state, same_on_all, sign_o_tx

PAYMENTS = int(os.environ.get("O_FLOW_PAYMENTS", "600"))
O_TXS = int(os.environ.get("O_FLOW_OTX", "60"))


class OFlowVolume(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 3
        self.setup_clean_chain = True
        # The invited user must be a verified user: the test is the identity provider of its network.
        self.provider = o_identity_provider.TestProvider.generate("testnet-operator") if o_identity_provider.available() else None
        provider_args = [self.provider.node_option()] if self.provider else []
        self.extra_args = [NO_DOC_CHECK + provider_args] * self.num_nodes
        self.rpc_timeout = 240

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def run_test(self):
        flow = Flow(self, "feature_o_flow_volume")
        n = self.nodes
        w = [x.get_wallet_rpc(self.default_wallet_name) for x in n]
        flow.fact("payments_requested", PAYMENTS)
        flow.fact("o_transactions_requested", O_TXS)

        def fund():
            # 130 blocks to node 0, then split its coins so that many payments can be in flight at once.
            self.generatetoaddress(n[0], 130, w[0].getnewaddress())
            for _ in range(4):
                w[0].sendmany("", {w[0].getnewaddress(): Decimal("20") for _ in range(50)})
            self.generate(n[0], 1)
            for i in (1, 2):
                w[0].sendmany("", {w[i].getnewaddress(): Decimal("5") for _ in range(40)})
            self.generate(n[0], 1)
            return {i: str(w[i].getbalance()) for i in range(3)}
        flow.check("VOL-01", "the three wallets are funded with many separate coins", fund)

        def payments():
            start = time.time()
            sent, mined_in = 0, []
            targets = [w[i].getnewaddress() for i in range(3)]
            while sent < PAYMENTS:
                batch = min(100, PAYMENTS - sent)
                for k in range(batch):
                    sender = (sent + k) % 3 if (sent + k) % 10 else 0
                    wallet = w[sender] if w[sender].getbalance() > 1 else w[0]
                    wallet.sendtoaddress(targets[(sent + k + 1) % 3], Decimal("0.01"))
                sent += batch
                self.sync_mempools(timeout=180)
                pool = same_on_all(n, lambda x: len(x.getrawmempool()))
                block = self.generate(n[(sent // 100) % 3], 1)[0]
                mined_in.append((pool, len(n[0].getblock(block)["tx"]) - 1))
            flow.fact("payments_sent", sent)
            flow.fact("mempool_size_then_transactions_mined_per_round", mined_in)
            flow.fact("payments_stage_seconds_on_this_machine", round(time.time() - start, 1))
            expect(same_on_all(n, lambda x: len(x.getrawmempool())) == 0, "transactions left in a mempool")
            return f"{sent} payments in {len(mined_in)} blocks"
        flow.check("VOL-02", f"{PAYMENTS} payments relay to every node and are all mined", payments, needs=["VOL-01"])

        def o_transactions():
            pubkey = w[1].getaddressinfo(w[1].getnewaddress("", "legacy"))["pubkey"]
            address = w[0].getnewaddress()
            expect(self.provider is not None,
                   "this python cannot sign as an identity provider (package 'cryptography' 45 or later needed)")
            data = json.dumps({"method": "test network operator"})
            signed_at = int(time.time())
            approval = self.provider.approve("user-0001", "USA", "OUSD", data, signed_at, 0, pubkey)
            verification = w[1].submituserverificationtx("user-0001", self.provider.provider_id, "USA", "OUSD", data,
                                                         approval, 0, pubkey, str(signed_at))
            self.generateblock(n[0], address, [sign_o_tx(w[1], verification["tx_hex"])], sync_fun=self.sync_blocks)
            signed, relayed = [], None
            now = n[0].getblock(n[0].getbestblockhash())["time"]
            for i in range(O_TXS):
                # Written by hand: no command builds an invitation transaction.
                signed.append(sign_o_tx(w[0], invitation_tx_hex(f"{i + 1:064x}", pubkey, 2, "USD", now, now + 86400)))
                w[0].lockunspent(False, [{"txid": v["txid"], "vout": v["vout"]} for v in n[0].decoderawtransaction(signed[-1])["vin"]])
            try:
                n[0].sendrawtransaction(signed[0])
                relayed = True
            except Exception as e:  # noqa: BLE001
                relayed = f"refused by the default relay rules: {str(e)[:60]}"
            flow.fact("first_o_transaction_relay", relayed)
            start = 1 if relayed is True else 0
            if relayed is True:
                self.sync_mempools(timeout=180)
                self.generate(n[1], 1)
            for k in range(start, len(signed), 20):
                # placed in blocks directly, 20 at a time, so that the count does not depend on the relay rules
                self.generateblock(n[k // 20 % 3], address, signed[k:k + 20], sync_fun=self.sync_blocks)
            w[0].lockunspent(True)
            txids = [n[0].decoderawtransaction(h)["txid"] for h in signed]
            confirmed = sum(1 for t in txids if w[0].gettransaction(t)["confirmations"] > 0)
            expect(confirmed == len(txids), f"only {confirmed} of {len(txids)} O transactions confirmed")
            return f"{confirmed} O transactions in blocks accepted by all nodes"
        flow.check("VOL-03", f"{O_TXS} O data transactions are mined into blocks that every node accepts", o_transactions, needs=["VOL-01"])

        def agree():
            same_on_all(n, lambda x: x.getbestblockhash())
            info = same_on_all(n, lambda x: {k: x.gettxoutsetinfo()[k] for k in ("height", "txouts", "hash_serialized_3")})
            flow.fact("coin_set", info)
            return f"height {info['height']}, {info['txouts']} coins, same hash on all nodes"
        flow.check("VOL-04", "every node holds the same chain and the same coin set", agree)

        flow.check("VOL-05", "every node reports the same O state", lambda: same_on_all(n, o_state))

        def invites_counted():
            stats = same_on_all(n, lambda x: x.getmeasurementstatistics())
            # The blocks carry invitations of their own for the verified user.
            carried = sum(block_invitations(n[0], h) for h in range(1, n[0].getblockcount() + 1))
            flow.fact("invitations_carried_by_blocks", carried)
            expect(carried > 0, "no block carried an invitation for the verified user")
            expect(stats["total_invites"] == carried,
                   f"{carried} invitations were carried by blocks and {O_TXS} sent by transactions, the nodes count {stats['total_invites']}")
            return stats
        flow.check("VOL-06", "the nodes count the invitations the blocks drew and none of those sent by transactions",
                   invites_counted, needs=["VOL-03"])

        def balances():
            total = sum(Decimal(str(x.getbalances()["mine"]["trusted"])) + Decimal(str(x.getbalances()["mine"]["immature"]))
                        for x in w)
            issued = Decimal(n[0].gettxoutsetinfo()["total_amount"])
            flow.fact("sum_of_the_three_wallets", str(total))
            flow.fact("total_amount_in_the_coin_set", str(issued))
            expect(total <= issued, "the wallets hold more than the chain contains")
            return f"wallets {total}, chain {issued}"
        flow.check("VOL-07", "the wallets never hold more than the chain contains", balances)

        def restart_all():
            before = same_on_all(n, lambda x: x.getbestblockhash())
            for i in range(3):
                self.restart_node(i)
            self.connect_nodes(0, 1)
            self.connect_nodes(1, 2)
            self.sync_all()
            expect(same_on_all(n, lambda x: x.getbestblockhash()) == before, "a node lost blocks over the restart")
            same_on_all(n, o_state)
            return "same chain and O state after restarting all three nodes"
        flow.check("VOL-08", "all three nodes restart and still agree", restart_all)
        flow.finish()


if __name__ == '__main__':
    OFlowVolume(__file__).main()
