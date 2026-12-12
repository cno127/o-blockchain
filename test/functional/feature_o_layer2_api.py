#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The Layer 2 PROTOTYPE commands of a node (test option -olayer2prototype).

A wallet pays a merchant, with and without a conversion; replayed, altered and
forged submissions are refused; the node is restarted and must come back to
the same state. The node never signs: this test holds the keys and builds the
bytes itself, so the byte form and the signed hash are written twice, here and
in the node, by different code.

Node 0 runs with the framework's -rpcdoccheck=1: every answer is compared to
the command's own documentation. Node 1 runs without the option.
"""
import hashlib
import struct

from test_framework.key import ECKey
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

DEPOSIT, WITHDRAW, PAY, PAY_CONVERT, SET_CONVERTER = 1, 2, 3, 4, 5
USD, EUR = 1, 2
ZERO = bytes(32)
FORMAT_VERSION = 3
COMMANDS = ["l2getstate", "l2getaccount", "l2submit", "l2getoperation", "l2makebatch", "l2setrates",
            "l2createpaymentrequest", "l2getpaymentrequest"]


class Party:
    def __init__(self, n):
        self.key = ECKey()
        self.key.set(bytes([0x4c]) + bytes(30) + bytes([n]), compressed=True)
        self.pub = self.key.get_pubkey().get_bytes()
        assert_equal(len(self.pub), 33)
        # account id = SHA256(algorithm byte 0x01, key length, key bytes)
        self.account = hashlib.sha256(bytes([1, 33]) + self.pub).digest()
        self.hex = self.account.hex()


def op_body(kind, frm, nonce, currency=0, amount=0, to=ZERO, converter=ZERO, recv_currency=0, recv_amount=0, flag=0, reference=ZERO):
    body = (bytes([kind]) + frm + to + converter + struct.pack("<IqIqQB", currency, amount, recv_currency, recv_amount, nonce, flag)
            + reference)
    assert_equal(len(body), 162)
    return body


def signed(instance, party, body):
    digest = hashlib.sha256(b"OL2O" + bytes([FORMAT_VERSION]) + instance + body).digest()
    sig = party.key.sign_ecdsa(digest, low_s=True, rfc6979=True)
    return (body + bytes([1]) + struct.pack("<H", len(party.pub)) + party.pub + struct.pack("<H", len(sig)) + sig).hex()


class OLayer2Api(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        self.extra_args = [["-olayer2prototype=1"], []]

    def balances(self, node, party):
        return {b["currency"]: b["amount"] for b in node.l2getaccount(party.hex)["balances"]}

    def run_test(self):
        node, plain_node = self.nodes
        wallet, merchant, converter, thief = Party(1), Party(2), Party(3), Party(5)

        self.log.info("The option is off by default: the commands print their help and refuse to answer")
        for name in COMMANDS:
            text = plain_node.help(name)
            assert text.startswith(name), text[:60]
            assert "PROTOTYPE" in text and "test credits" in text, name
        assert_raises_rpc_error(-1, "The Layer 2 prototype is off", plain_node.l2getstate)
        assert_raises_rpc_error(-1, "The Layer 2 prototype is off", plain_node.l2submit, "00")
        assert_raises_rpc_error(-1, "The Layer 2 prototype is off", plain_node.l2makebatch)

        self.log.info("An empty instance")
        state = node.l2getstate()
        instance = bytes.fromhex(state["instance"])
        genesis = bytes.fromhex(node.getblockhash(0))[::-1]
        assert_equal(instance, hashlib.sha256(b"OL2I" + genesis).digest())
        assert_equal((state["batch_count"], state["queued"], state["rates"]), (0, 0, []))
        empty_root = state["root"]
        assert_equal(node.l2getaccount(wallet.hex), {"account": wallet.hex, "nonce": 0, "converter": False, "balances": []})
        assert_equal(node.l2makebatch()["made"], False)

        self.log.info("Test credits, the converter's consent, a rate table; one batch")
        rates = [{"currency": USD, "num": 100, "den": 1}, {"currency": EUR, "num": 110, "den": 1}]
        assert_equal(node.l2setrates(rates), {"rates": 2})
        assert_raises_rpc_error(-8, "strictly ascending", node.l2setrates, rates[::-1])
        ids = [node.l2submit(signed(instance, wallet, op_body(DEPOSIT, wallet.account, 0, USD, 5000)))["operation_id"],
               node.l2submit(signed(instance, converter, op_body(DEPOSIT, converter.account, 0, EUR, 4000)))["operation_id"],
               node.l2submit(signed(instance, converter, op_body(SET_CONVERTER, converter.account, 1, flag=1)))["operation_id"]]
        assert_equal(node.l2getoperation(ids[0]), {"operation_id": ids[0], "state": "queued", "batch": 0, "position": 0, "status": ""})
        assert_equal(node.l2getstate()["queued"], 3)
        made = node.l2makebatch()
        assert_equal((made["made"], made["batch"], made["operations"], made["applied"]), (True, 1, 3, 3))
        assert made["root"] != empty_root
        assert_equal(node.l2getoperation(ids[2]), {"operation_id": ids[2], "state": "applied", "batch": 1, "position": 2, "status": "ok"})
        assert_equal(self.balances(node, wallet), {USD: 5000})
        assert_equal(node.l2getaccount(converter.hex)["converter"], True)

        self.log.info("The merchant asks for 300 USD; the wallet pays it")
        request = node.l2createpaymentrequest(merchant.hex, USD, 300, "order 1")
        assert_equal((request["payee"], request["currency"], request["amount"], request["reference"], request["paid"]),
                     (merchant.hex, USD, 300, "order 1", False))
        rid = bytes.fromhex(request["request_id"])
        pay_hex = signed(instance, wallet, op_body(PAY, wallet.account, 1, USD, 300, to=merchant.account, reference=rid))
        pay_id = node.l2submit(pay_hex)["operation_id"]
        assert_equal(pay_id, hashlib.sha256(bytes.fromhex(pay_hex)).hexdigest())
        assert_equal(node.l2getpaymentrequest(request["request_id"])["paid"], False)  # queued is not paid
        assert_equal(node.l2makebatch()["batch"], 2)
        paid = node.l2getpaymentrequest(request["request_id"])
        assert_equal((paid["paid"], paid["batch"], paid["operation_id"], paid["payer"], paid["received"]), (True, 2, pay_id, wallet.hex, 300))
        assert_equal(self.balances(node, merchant), {USD: 300})

        self.log.info("The merchant asks for 909 EUR; the wallet holds USD and pays through the converter, in one operation")
        request_eur = node.l2createpaymentrequest(merchant.hex, EUR, 909, "order 2")
        rid_eur = bytes.fromhex(request_eur["request_id"])
        # the wallet accepts a rate that gives 909 for 1000 or better; today's table gives exactly 909
        conv_hex = signed(instance, wallet, op_body(PAY_CONVERT, wallet.account, 2, USD, 1000, to=merchant.account, converter=converter.account,
                                                    recv_currency=EUR, recv_amount=909, reference=rid_eur))
        conv_id = node.l2submit(conv_hex)["operation_id"]
        assert_equal(node.l2makebatch()["applied"], 1)
        paid = node.l2getpaymentrequest(request_eur["request_id"])
        assert_equal((paid["paid"], paid["batch"], paid["operation_id"], paid["received"]), (True, 3, conv_id, 909))
        assert_equal(self.balances(node, wallet), {USD: 3700})
        assert_equal(self.balances(node, merchant), {USD: 300, EUR: 909})
        assert_equal(self.balances(node, converter), {USD: 1000, EUR: 3091})  # nothing created, nothing destroyed

        self.log.info("Below the wallet's worst rate the payment fails and nothing moves")
        node.l2setrates([{"currency": USD, "num": 90, "den": 1}, {"currency": EUR, "num": 110, "den": 1}])
        request_3 = node.l2createpaymentrequest(merchant.hex, EUR, 909, "order 3")
        low_hex = signed(instance, wallet, op_body(PAY_CONVERT, wallet.account, 3, USD, 1000, to=merchant.account, converter=converter.account,
                                                   recv_currency=EUR, recv_amount=909, reference=bytes.fromhex(request_3["request_id"])))
        low_id = node.l2submit(low_hex)["operation_id"]
        assert_equal(node.l2makebatch()["applied"], 0)
        assert_equal(node.l2getoperation(low_id), {"operation_id": low_id, "state": "failed", "batch": 4, "position": 0, "status": "below_worst_rate"})
        assert_equal(node.l2getpaymentrequest(request_3["request_id"])["paid"], False)
        assert_equal(self.balances(node, wallet), {USD: 3700})
        node.l2setrates(rates)

        self.log.info("Replayed, altered and forged submissions are refused before any batch")
        for replay in (pay_hex, conv_hex):
            assert_raises_rpc_error(-27, "already known", node.l2submit, replay)
        body = op_body(PAY, wallet.account, 3, USD, 10, to=merchant.account)
        good = signed(instance, wallet, body)
        altered = bytearray.fromhex(good)
        altered[101] ^= 1  # the low byte of the amount
        assert_raises_rpc_error(-26, "Not signed by the account", node.l2submit, altered.hex())
        thief_body = op_body(PAY, wallet.account, 3, USD, 3000, to=thief.account)
        assert_raises_rpc_error(-26, "Not signed by the account", node.l2submit, signed(instance, thief, thief_body))
        # the thief's signature under the wallet's key
        forged = bytearray.fromhex(signed(instance, thief, thief_body))
        forged[165:198] = wallet.pub
        assert_raises_rpc_error(-26, "Not signed by the account", node.l2submit, forged.hex())
        # signed by the wallet, for another instance
        assert_raises_rpc_error(-26, "Not signed by the account", node.l2submit, signed(bytes(32), wallet, body))
        assert_raises_rpc_error(-22, "Not the byte form", node.l2submit, good + "00")
        assert_raises_rpc_error(-22, "Not the byte form", node.l2submit, good[:-2])
        assert_raises_rpc_error(-22, "Not the byte form", node.l2submit, "00")
        assert_raises_rpc_error(-8, "64 hex characters", node.l2getaccount, "00")
        assert_raises_rpc_error(-8, "No payment request", node.l2getpaymentrequest, "00" * 32)
        assert_raises_rpc_error(-8, "amount must be positive", node.l2createpaymentrequest, merchant.hex, USD, 0, "x")
        assert_equal(node.l2getstate()["queued"], 0)
        assert_equal(node.l2getoperation("11" * 32)["state"], "unknown")

        self.log.info("More than the wallet holds: in a batch, failed, nothing moved; and it does not pay the request")
        request_4 = node.l2createpaymentrequest(merchant.hex, USD, 9000, "order 4")
        big_id = node.l2submit(signed(instance, wallet, op_body(PAY, wallet.account, 3, USD, 9000, to=merchant.account,
                                                                 reference=bytes.fromhex(request_4["request_id"]))))["operation_id"]
        assert_equal(node.l2makebatch()["applied"], 0)
        assert_equal(node.l2getoperation(big_id)["status"], "insufficient_funds")
        assert_equal(node.l2getpaymentrequest(request_4["request_id"])["paid"], False)

        self.log.info("Restart: the node replays its log to the same state; an operation still queued is not kept")
        queued_id = node.l2submit(good)["operation_id"]
        before = node.l2getstate()
        assert_equal((before["batch_count"], before["queued"]), (5, 1))
        self.restart_node(0, extra_args=["-olayer2prototype=1"])
        after = node.l2getstate()
        assert_equal((after["instance"], after["batch_count"], after["root"], after["queued"]), (before["instance"], 5, before["root"], 0))
        assert_equal(after["rates"], rates)
        assert_equal(node.l2getoperation(queued_id)["state"], "unknown")
        assert_equal(node.l2getoperation(conv_id), {"operation_id": conv_id, "state": "applied", "batch": 3, "position": 0, "status": "ok"})
        assert_equal(node.l2getpaymentrequest(request_eur["request_id"]), paid)
        assert_equal(node.l2getpaymentrequest(request_3["request_id"])["paid"], False)
        assert_equal(self.balances(node, merchant), {USD: 300, EUR: 909})
        assert_raises_rpc_error(-27, "already known", node.l2submit, pay_hex)
        # and it goes on: the operation that was lost with the queue is submitted again and applies
        node.l2submit(good)
        assert_equal(node.l2makebatch()["batch"], 6)
        assert_equal(self.balances(node, merchant), {USD: 310, EUR: 909})

        self.log.info("Restart without the option: the commands are off again, the log stays")
        self.restart_node(0, extra_args=[])
        assert_raises_rpc_error(-1, "The Layer 2 prototype is off", node.l2getstate)
        self.restart_node(0, extra_args=["-olayer2prototype=1"])
        assert_equal(node.l2getstate()["batch_count"], 6)


if __name__ == '__main__':
    OLayer2Api(__file__).main()
