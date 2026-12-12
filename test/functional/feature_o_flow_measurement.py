#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""O flow test 3: identity, invitation, measurement, validation.

The chain of steps a measurer goes through, carried by real transactions between
two nodes: a user verification, an invitation, a water price, an exchange rate,
a validation, then the averages. Each step is judged on what the *other* node
ends up knowing, because a measurement only counts if every node agrees on it.

Then two commands that write on one node without a transaction, to see whether
the nodes still agree afterwards, and a restart.
"""
import json

from test_framework.test_framework import BitcoinTestFramework
from o_flow import NO_DOC_CHECK, Flow, data_output_hex, expect, o_state, same_on_all, sign_o_tx


class OFlowMeasurement(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        self.extra_args = [NO_DOC_CHECK] * self.num_nodes

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def log_lines(self, node, since, needle="O Validation"):
        with open(node.debug_log_path, "rb") as f:
            f.seek(since)
            text = f.read().decode("utf-8", errors="replace")
        return [line.split("Z ", 1)[-1].strip() for line in text.splitlines() if needle in line]

    def log_size(self, node):
        with open(node.debug_log_path, "rb") as f:
            return f.seek(0, 2)

    def run_test(self):
        flow = Flow(self, "feature_o_flow_measurement")
        a, b = self.nodes
        wa = a.get_wallet_rpc(self.default_wallet_name)
        wb = b.get_wallet_rpc(self.default_wallet_name)
        self.generatetoaddress(a, 101, wa.getnewaddress())
        wa.sendtoaddress(wb.getnewaddress(), 50)
        self.generate(a, 1)
        measurer_pubkey = wb.getaddressinfo(wb.getnewaddress("", "legacy"))["pubkey"]
        invite_id = "a1" * 32
        stats0 = same_on_all([a, b], lambda n: n.getmeasurementstatistics())
        flow.fact("measurement_statistics_at_start", stats0)

        mining_address = wa.getnewaddress()

        def carry(prefix, what, wallet, node, needs_extra=()):
            """Steps 02 to 04 for one O transaction: sign, relay under the default rules, get it into a
            block, and read what node B logged about that block. A transaction the relay rules refuse is
            still put in a block directly, so that the rest of the flow can be followed."""
            build = f"{prefix}-01"
            state = {}

            def sign():
                state["hex"] = sign_o_tx(wallet, flow.values[build]["tx_hex"])
                data = data_output_hex(a, state["hex"])
                flow.fact(f"{prefix}_data_output_bytes", len(data) // 2)
                flow.fact(f"{prefix}_data_output_hex_head", data[:44])
                return f"signed, data output of {len(data) // 2} bytes"
            flow.check(f"{prefix}-02", f"the wallet funds and signs the {what}", sign, needs=[build, *needs_extra])

            def relay():
                state["txid"] = node.sendrawtransaction(state["hex"])
                self.sync_mempools()
                expect(state["txid"] in b.getrawmempool() and state["txid"] in a.getrawmempool(),
                       "accepted by the sender but not relayed to the other node")
                state["relayed"] = True
                return "accepted and relayed"
            flow.check(f"{prefix}-03", f"the {what} is accepted and relayed under the node's default rules", relay,
                       needs=[f"{prefix}-02"])

            def in_block():
                mark = self.log_size(b)
                if state.get("relayed"):
                    block = self.generate(a, 1)[0]
                else:
                    block = self.generateblock(a, mining_address, [state["hex"]])["hash"]
                    self.sync_blocks()
                txid = a.decoderawtransaction(state["hex"])["txid"]
                expect(txid in b.getblock(block)["tx"], "the transaction is not in the block node B received")
                state["log"] = self.log_lines(b, mark)
                flow.fact(f"{prefix}_node_B_log", state["log"])
                return "in a block accepted by both nodes" + ("" if state.get("relayed") else " (placed in the block directly)")
            flow.check(f"{prefix}-04", f"a block carrying the {what} is accepted by both nodes", in_block,
                       needs=[f"{prefix}-02"])

            def read():
                lines = state["log"]
                expect(not any("Could not determine O transaction type" in line for line in lines),
                       "node B could not read it as an O transaction (its log: 'Could not determine O transaction type')")
                expect(lines, "node B logged nothing about it: the transaction was not seen as an O transaction")
                refused = [line for line in lines if "Invalid" in line or "not verified" in line or "not found" in line]
                expect(not refused, "node B read it and refused it: " + " / ".join(refused))
                return lines
            flow.check(f"{prefix}-05", f"the other node reads the {what} from the block and accepts it", read,
                       needs=[f"{prefix}-04"])

        # ---- identity ----------------------------------------------------------------------------
        def create_user():
            r = wb.submituserverificationtx("user-0001", "brightid", "USA", "OUSD", json.dumps({"score": 95}),
                                            "ab" * 64)
            expect("tx_hex" in r, f"no transaction returned: {r}")
            return r
        flow.check("ID-01", "the wallet of a new user builds its user-verification transaction", create_user)
        carry("ID", "user verification", wb, b)

        # ---- invitation --------------------------------------------------------------------------
        def create_invite():
            r = wa.submitinvitetx(invite_id, measurer_pubkey, "water_price", "USD", "1900000000")
            expect("tx_hex" in r, f"no transaction returned: {r}")
            return r
        flow.check("INV-01", "an invitation transaction is built", create_invite)
        carry("INV", "invitation", wa, a)

        def invite_counted():
            stats = same_on_all([a, b], lambda n: n.getmeasurementstatistics())
            invites = same_on_all([a, b], lambda n: len(n.getactiveinvites()))
            expect(stats["total_invites"] >= 1 or invites >= 1,
                   f"no node counts the invitation (total_invites {stats['total_invites']}, active {invites})")
            return f"total_invites {stats['total_invites']}, active {invites}"
        flow.check("INV-06", "both nodes count the invitation", invite_counted, needs=["INV-04"])

        # ---- water price -------------------------------------------------------------------------
        def create_water():
            r = wb.submitwaterpricetx("USD", "1500000", invite_id, "url", "https://example.org/water-1l")
            expect("tx_hex" in r, f"no transaction returned: {r}")
            return r
        flow.check("WP-01", "the invited measurer's wallet builds a water-price transaction", create_water)
        carry("WP", "water price", wb, b)

        def water_counted():
            stats = same_on_all([a, b], lambda n: n.getmeasurementstatistics())
            expect(stats["total_water_prices"] == stats0["total_water_prices"] + 1,
                   f"total_water_prices is {stats['total_water_prices']}")
            return stats
        flow.check("WP-06", "both nodes count exactly one water price", water_counted, needs=["WP-04", "INV-06"])

        def average():
            value = same_on_all([a, b], lambda n: n.getaveragewaterprice("USD", 7))
            flow.fact("average_water_price_USD", value)
            return value
        flow.check("WP-07", "both nodes give the same average water price for USD", average, needs=["WP-06"])

        # ---- exchange rate -----------------------------------------------------------------------
        def create_rate():
            r = wb.submitexchangeratetx("OUSD", "USD", "1500000", "b2" * 32, "https://example.org/ousd-usd")
            expect("tx_hex" in r, f"no transaction returned: {r}")
            return r
        flow.check("XR-01", "a measurer's wallet builds an exchange-rate transaction", create_rate)
        carry("XR", "exchange rate", wb, b)

        # ---- validation --------------------------------------------------------------------------
        def create_validation():
            r = wa.submitvalidationtx("c3" * 32, "water_price", True, "source page checked")
            expect("tx_hex" in r, f"no transaction returned: {r}")
            return r
        flow.check("VAL-01", "a validator's wallet builds a validation transaction", create_validation)
        carry("VAL", "validation", wa, a)

        # ---- refusals ----------------------------------------------------------------------------
        def uninvited():
            before = b.getmeasurementstatistics()["total_water_prices"]
            r = wa.submitwaterpricetx("USD", "9900000", "d4" * 32, "url", "https://example.org/no-invite")
            self.generateblock(a, mining_address, [sign_o_tx(wa, r["tx_hex"])])
            self.sync_blocks()
            after = same_on_all([a, b], lambda n: n.getmeasurementstatistics()["total_water_prices"])
            expect(after == before, "a water price without an invitation was counted")
            return "not counted"
        flow.check("NEG-01", "a water price sent without an invitation is not counted", uninvited, needs=["WP-01"])

        # ---- writes that bypass the chain --------------------------------------------------------
        flow.check("LOC-00", "both nodes report the same O state before the local commands",
                   lambda: same_on_all([a, b], o_state))

        def local_invites():
            created = a.createinvites(3, "water", "USD")
            flow.fact("createinvites_returned", len(created))
            self.generate(a, 2)
            same_on_all([a, b], o_state)
            return "nodes still agree"
        flow.check("LOC-01", "after 'createinvites' on one node, both nodes still report the same O state",
                   local_invites, needs=["LOC-00"])

        def local_water():
            a.submitwaterpricewithvalidation("USD", 1.5, "user_online", "https://example.org/water-1l")
            self.generate(a, 2)
            same_on_all([a, b], o_state)
            return "nodes still agree"
        flow.check("LOC-02", "after 'submitwaterpricewithvalidation' on one node, both nodes still report the same O state",
                   local_water, needs=["LOC-00"])

        # ---- restart -----------------------------------------------------------------------------
        def restart():
            before = o_state(a)
            self.restart_node(0)
            self.connect_nodes(0, 1)
            self.sync_all()
            expect(o_state(a) == before, "node A reports a different O state after a restart")
            return "same O state after restart"
        flow.check("PER-01", "node A keeps its O state over a restart", restart)
        flow.finish()


if __name__ == '__main__':
    OFlowMeasurement(__file__).main()
