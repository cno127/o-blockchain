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
import time
from fractions import Fraction

from test_framework import o_identity_provider
from test_framework.test_framework import BitcoinTestFramework
from o_flow import (NO_DOC_CHECK, Flow, block_invitation_list, data_output_hex, expect, invitation_script_hex,
                    invitation_tx_hex, o_state, same_on_all, sign_o_tx)


class OFlowMeasurement(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        # Issue #55: a test network has the identity provider its operator gives every node at
        # start-up. Here the test is the operator: it makes the key and signs the approvals.
        self.provider = o_identity_provider.TestProvider.generate("testnet-operator") if o_identity_provider.available() else None
        provider_args = [self.provider.node_option()] if self.provider else []
        self.extra_args = [NO_DOC_CHECK + provider_args] * self.num_nodes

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
        validator_pubkey = wa.getaddressinfo(wa.getnewaddress("", "legacy"))["pubkey"]
        validator2_pubkey = wa.getaddressinfo(wa.getnewaddress("", "legacy"))["pubkey"]

        drawn = {}

        def drawn_id(name, kind):
            """The identifier of an invitation a block drew for the measurer (kind 2: water price, 3: exchange
            rate). A block is mined for it the first time a name is asked, and both nodes must read it alike."""
            if name not in drawn:
                self.generate(a, 1)
                tip = a.getblockcount()
                same_on_all([a, b], lambda n: block_invitation_list(n, tip))
                mine = [i for i in block_invitation_list(a, tip) if i["user"] == measurer_pubkey and i["kind"] == kind]
                expect(len(mine) == 1, f"block {tip} carries {len(mine)} invitations of kind {kind} for the measurer, not one")
                drawn[name] = mine[0]["id"]
            return drawn[name]

        def mine_quietly(wallet, tx_hex):
            """Put an O transaction in a block without making a numbered step of it."""
            self.generateblock(a, mining_address, [sign_o_tx(wallet, tx_hex)])
            self.sync_blocks()

        def verify_user(wallet, user_id, pubkey):
            """The provider approves a user for a public key; the user's wallet builds the transaction."""
            expect(self.provider is not None,
                   "this python cannot sign as an identity provider (package 'cryptography' 45 or later needed)")
            data = json.dumps({"method": "test network operator"})
            signed_at = int(time.time())
            approval = self.provider.approve(user_id, "USA", "OUSD", data, signed_at, 0, pubkey)
            return wallet.submituserverificationtx(user_id, self.provider.provider_id, "USA", "OUSD", data,
                                                   approval, 0, pubkey, str(signed_at))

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
                refused = [line for line in lines if "Invalid" in line or "not verified" in line or "not found" in line
                           or "was not invited" in line or "is over" in line or "already validated" in line]
                expect(not refused, "node B read it and refused it: " + " / ".join(refused))
                return lines
            flow.check(f"{prefix}-05", f"the other node reads the {what} from the block and accepts it", read,
                       needs=[f"{prefix}-04"])

        # ---- identity ----------------------------------------------------------------------------
        def create_user():
            # The provider approves this user for this public key at this time; the user's wallet
            # then submits exactly what was approved.
            r = verify_user(wb, "user-0001", measurer_pubkey)
            expect("tx_hex" in r, f"no transaction returned: {r}")
            return r
        flow.check("ID-01", "the wallet of a new user builds its user-verification transaction", create_user)
        carry("ID", "user verification", wb, b)

        def verify_validators():
            # Two more verified users of the same currency: the blocks draw the validators of a measurement
            # among the eligible users, the measurer left out (issue #19).
            for user_id, pubkey in (("user-0002", validator_pubkey), ("user-0003", validator2_pubkey)):
                mine_quietly(wa, verify_user(wa, user_id, pubkey)["tx_hex"])
            return "two validators verified"
        flow.check("VAL-00", "two more users are verified: the validators the blocks will draw", verify_validators,
                   needs=["ID-04"])

        def validate(measurement_id, kind="water_price"):
            """A block draws the two validators of a measurement; the wallet of each one answers yes."""
            self.generate(a, 1)
            tip = a.getblockcount()
            same_on_all([a, b], lambda n: block_invitation_list(n, tip))
            seats = [i for i in block_invitation_list(a, tip) if i["measurement"] == measurement_id]
            expect(len(seats) == 2, f"block {tip} carries {len(seats)} invitations to validate the measurement, not two")
            expect(sorted(s["user"] for s in seats) == sorted([validator_pubkey, validator2_pubkey]),
                   "the validators drawn are not the two other verified users")
            for seat in seats:
                r = wa.submitvalidationtx(measurement_id, kind, True, "source page checked", seat["user"])
                mine_quietly(wa, r["tx_hex"])

        # ---- invitation --------------------------------------------------------------------------
        def create_invite():
            # No command builds an invitation: the message is written here by hand. First check the
            # writing against the node's own: an invitation a block drew, written again from its fields,
            # must give the same bytes.
            self.generate(a, 1)  # the first block after the verification: it draws the verified user
            tip = a.getblockcount()
            drawn_by_block = block_invitation_list(a, tip)
            expect(drawn_by_block, f"block {tip} carries no invitation for the verified user")
            for own in drawn_by_block:
                rewritten = invitation_script_hex(invite_id=own["id"], **{k: v for k, v in own.items() if k != "id"})
                expect(rewritten == own["script"], "an invitation written by hand differs from the one the node wrote")
            now = a.getblock(a.getbestblockhash())["time"]
            return {"tx_hex": invitation_tx_hex(invite_id, measurer_pubkey, 2, "USD", now, now + 86400)}
        flow.check("INV-01", "an invitation transaction is written by hand, in the form the node writes (no command builds one)",
                   create_invite, needs=["ID-04"])

        def invite_mined():
            mark = self.log_size(b)
            signed = sign_o_tx(wa, flow.values["INV-01"]["tx_hex"])
            block = self.generateblock(a, mining_address, [signed])["hash"]
            self.sync_blocks()
            expect(a.decoderawtransaction(signed)["txid"] in b.getblock(block)["tx"], "the transaction is not in the block node B received")
            lines = self.log_lines(b, mark)
            expect(any("an invitation carried by a transaction is not accepted" in line for line in lines),
                   "node B did not say it read an invitation and left it: " + " / ".join(lines)[:300])
            return "mined; node B read the invitation and did not store it"
        flow.check("INV-04", "a block carrying that transaction is accepted by both nodes, and the other node does not store the invitation",
                   invite_mined, needs=["INV-01"])

        def invite_counted():
            # Nobody invites: the nodes count the invitations the blocks drew, and not the one a transaction carried.
            stats = same_on_all([a, b], lambda n: n.getmeasurementstatistics())
            carried = sum(len(block_invitation_list(a, h)) for h in range(1, a.getblockcount() + 1))
            expect(carried > 0, "no block carried an invitation for the verified user")
            expect(stats["total_invites"] == carried,
                   f"the blocks carry {carried} invitations and one came by a transaction; the nodes count {stats['total_invites']}")
            return f"total_invites {stats['total_invites']}, all carried by blocks"
        flow.check("INV-06", "both nodes count the invitations the blocks drew, and not the one a transaction carried",
                   invite_counted, needs=["INV-04"])

        # ---- water price -------------------------------------------------------------------------
        def create_water():
            # Signed with the key the measurer is verified with and was invited on.
            r = wb.submitwaterpricetx("USD", "1500000", drawn_id("water", 2), "url", "https://example.org/water-1l", measurer_pubkey)
            expect("tx_hex" in r, f"no transaction returned: {r}")
            expect(r["measurer"] == measurer_pubkey, f"signed with another key: {r['measurer']}")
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
            # 'getaveragewaterprice' gives an average from five measurements on; with one, the
            # command that gives the average with its confidence is read.
            # Stored, and not counted yet: no validator has answered.
            try:
                counted = a.getaveragewaterpricewithconfidence("USD", 7)["measurement_count"]
            except Exception:
                counted = 0
            expect(counted == 0, f"{counted} water price counted before any validator answered")
            validate(flow.values["WP-01"]["measurement_id"])
            value = same_on_all([a, b], lambda n: n.getaveragewaterpricewithconfidence("USD", 7))
            flow.fact("average_water_price_USD", value)
            expect(value["measurement_count"] == 1, f"{value['measurement_count']} measurements, not 1")
            # One measurement of 1.50 dollars, carried as 1,500,000: the average is in dollars.
            expect(abs(float(value["average_price"]) - 1.5) < 1e-9, f"the average is {value['average_price']}, not 1.5")
            expect(not value["is_statistically_significant"], "one measurement was given as significant")
            return value
        flow.check("WP-07", "both nodes give the same average water price for USD", average, needs=["WP-05"])

        def non_metric_bottle():
            # A bottle that is not a liter and not metric: 1.69 dollars for 33.8 US fluid ounces.
            r = wb.submitwaterpricetx("USD", "1690000", drawn_id("bottle", 2), "url", "https://example.org/water-33.8-fl-oz",
                                      measurer_pubkey, "33.8", "US fl oz")
            expect(r["container"] == "33.800 US fl oz", f"the container was read as {r['container']}")
            # Worked out here, apart from the node, from the definition of the US gallon:
            # 231 cubic inches of 2.54 cm, 128 fluid ounces to the gallon.
            liters = Fraction("33.8") * 231 * Fraction("0.254") ** 3 / 128
            expect(abs(float(r["container_liters"]) - int(liters * 1000000) / 1000000) < 1e-9,
                   f"the wallet gives a container of {r['container_liters']} liters, not {float(liters):.6f}")
            per_liter = int(Fraction(1690000) / liters)
            expect(per_liter == 1690701, f"this test computes {per_liter}")
            expect(abs(float(r["price_per_liter"]) * 1000000 - per_liter) < 0.001,
                   f"the wallet gives {r['price_per_liter']} a liter, not {per_liter / 1000000}")
            mine_quietly(wb, r["tx_hex"])
            validate(r["measurement_id"])
            value = same_on_all([a, b], lambda n: n.getaveragewaterpricewithconfidence("USD", 7))
            expect(value["measurement_count"] == 2, f"{value['measurement_count']} measurements, not 2")
            # The average of 1.50 a liter and 1.690701 a liter, not of 1.50 and the 1.69 paid.
            wanted = (1500000 + per_liter) / 2 / 1000000
            expect(abs(float(value["average_price"]) - wanted) < 1e-9, f"the average is {value['average_price']}, not {wanted}")
            # Not one container of about a liter, and an ounce without its system: refused by the wallet.
            for quantity, unit in (("0.5", "L"), ("1", "US gal"), ("33.8", "fl oz")):
                try:
                    wb.submitwaterpricetx("USD", "1690000", "c3" * 32, "url", "https://example.org/x", measurer_pubkey, quantity, unit)
                except Exception:
                    continue
                expect(False, f"a container of {quantity} {unit} was accepted")
            return value
        flow.check("WP-08", "a bottle of 33.8 US fluid ounces is averaged at its price per liter, the same on both nodes",
                   non_metric_bottle, needs=["WP-07"])

        def invitation_serves_once():
            # The invitation of WP-01 has carried its measurement: a second one with it is not counted.
            before = same_on_all([a, b], lambda n: n.getmeasurementstatistics()["total_water_prices"])
            r = wb.submitwaterpricetx("USD", "1550000", drawn_id("water", 2), "url", "https://example.org/water-again", measurer_pubkey)
            mine_quietly(wb, r["tx_hex"])
            after = same_on_all([a, b], lambda n: n.getmeasurementstatistics()["total_water_prices"])
            expect(after == before, f"a second measurement with the same invitation was counted ({before} -> {after})")
            return "not counted"
        flow.check("WP-09", "a second water price with an invitation that has served is not counted",
                   invitation_serves_once, needs=["WP-08"])

        def drawn_invitation():
            # Nobody sent this invitation: the block drew the verified user and carries it.
            tip = a.getblockcount()
            expect(same_on_all([a, b], lambda n: block_invitation_list(n, tip)) is not None, "the nodes read other invitations")
            mine = [i for i in block_invitation_list(a, tip) if i["user"] == measurer_pubkey and i["kind"] == 2]
            expect(len(mine) == 1, f"the last block carries {len(mine)} water price invitations for the verified user, not one")
            before = same_on_all([a, b], lambda n: n.getmeasurementstatistics()["total_water_prices"])
            r = wb.submitwaterpricetx("USD", "1510000", mine[0]["id"], "url", "https://example.org/water-drawn", measurer_pubkey)
            mine_quietly(wb, r["tx_hex"])
            drawn["WP-10 measurement"] = r["measurement_id"]
            drawn["WP-10 height"] = a.getblockcount()
            after = same_on_all([a, b], lambda n: n.getmeasurementstatistics()["total_water_prices"])
            expect(after == before + 1, f"the water price sent with the block's invitation was not counted ({before} -> {after})")
            return f"invitation of block {tip}"
        flow.check("WP-10", "a water price sent with an invitation that a block drew is counted on both nodes",
                   drawn_invitation, needs=["WP-09"])

        # ---- exchange rate -----------------------------------------------------------------------
        def create_rate():
            # An exchange rate needs an invitation of its own.
            r = wb.submitexchangeratetx("OUSD", "USD", "1500000", drawn_id("rate", 3), "https://example.org/ousd-usd", measurer_pubkey)
            expect("tx_hex" in r, f"no transaction returned: {r}")
            return r
        flow.check("XR-01", "a measurer's wallet builds an exchange-rate transaction", create_rate)
        carry("XR", "exchange rate", wb, b)

        # ---- validation --------------------------------------------------------------------------
        def create_validation():
            # The water price of WP-10 waits for its validators: the first block after it drew the two other
            # verified users, once. The wallet of the first one answers yes.
            measurement_id = drawn["WP-10 measurement"]
            self.generate(a, 1)
            first, tip = drawn["WP-10 height"] + 1, a.getblockcount()
            seats = [i for h in range(first, tip + 1) for i in block_invitation_list(a, h) if i["measurement"] == measurement_id]
            expect(len(seats) == 2, f"blocks {first} to {tip} carry {len(seats)} invitations to validate the measurement, not two")
            expect(all(i["measurement"] != measurement_id for i in block_invitation_list(a, first + 1)) or first == tip,
                   "the validators of the measurement were invited again by the next block")
            drawn["VAL seats"] = seats
            r = wa.submitvalidationtx(measurement_id, "water_price", True, "source page checked", seats[0]["user"])
            expect("tx_hex" in r, f"no transaction returned: {r}")
            return r
        flow.check("VAL-01", "an invited validator's wallet builds a validation transaction", create_validation,
                   needs=["WP-10", "VAL-00"])
        carry("VAL", "validation", wa, a)

        def two_yes():
            measurement_id = drawn["WP-10 measurement"]
            count = lambda: same_on_all([a, b], lambda n: n.getaveragewaterpricewithconfidence("USD", 7))["measurement_count"]
            before = count()
            # The measurer about their own measurement: nobody invited them, the answer is not read.
            r = wb.submitvalidationtx(measurement_id, "water_price", True, "my own measurement", measurer_pubkey)
            mine_quietly(wb, r["tx_hex"])
            expect(count() == before, "the measurement counts after its measurer validated it")
            # The second invited validator says yes: two yes, the measurement counts.
            r = wa.submitvalidationtx(measurement_id, "water_price", True, "source page checked", drawn["VAL seats"][1]["user"])
            mine_quietly(wa, r["tx_hex"])
            after = count()
            expect(after == before + 1, f"two invited validators said yes and the count went from {before} to {after}")
            return f"{after} water prices count"
        flow.check("VAL-06", "a measurement counts once its two invited validators said yes, and not for its measurer's own answer",
                   two_yes, needs=["VAL-04"])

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

        def invited_by_a_transaction():
            # The invitation of INV-01 was carried by an ordinary transaction and mined (INV-04): it invites nobody.
            before = same_on_all([a, b], lambda n: n.getmeasurementstatistics()["total_water_prices"])
            r = wb.submitwaterpricetx("USD", "1520000", invite_id, "url", "https://example.org/water-tx-invite", measurer_pubkey)
            mine_quietly(wb, r["tx_hex"])
            after = same_on_all([a, b], lambda n: n.getmeasurementstatistics()["total_water_prices"])
            expect(after == before, f"a water price sent with an invitation that came by a transaction was counted ({before} -> {after})")
            return "not counted"
        flow.check("INV-07", "a water price sent with an invitation that came by a transaction is not counted",
                   invited_by_a_transaction, needs=["INV-04", "WP-01"])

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
