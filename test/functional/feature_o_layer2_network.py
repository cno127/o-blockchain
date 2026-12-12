#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Several Layer 2 PROTOTYPE processes: one batch maker, followers that re-run its batches.

Node 0 makes the batches. Nodes 1 and 2 are followers: each re-runs every batch
handed to it and applies it only when it reaches the root the maker announced.
Node 3 runs without the option.

The nodes do not send Layer 2 data to each other. This test is the carrier
(`carry`): it reads a follower's waiting operations and hands them to the
maker, and it reads the maker's batches and hands them to the followers, the
way an operator's small relay would, with the commands l2getpending,
l2getbatch and l2receivebatch.

Checked: payments with and without a conversion, handed to the maker and to a
follower, leave the three nodes on the same root and the same balances after
each batch; a follower that is restarted or left behind catches up to the same
root; an altered, skipped or foreign batch is refused by a follower, which
stays on its last good root while the other follower goes on.
"""
import hashlib
import struct

from test_framework.authproxy import JSONRPCException
from test_framework.key import ECKey
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

DEPOSIT, WITHDRAW, PAY, PAY_CONVERT, SET_CONVERTER = 1, 2, 3, 4, 5
USD, EUR = 1, 2
ZERO = bytes(32)
FORMAT_VERSION = 3
NEW_COMMANDS = ["l2getbatch", "l2receivebatch", "l2getpending"]
FOLLOWER_ARGS = ["-olayer2prototype=1", "-olayer2role=follower", "-olayer2maker=node 0 of this test"]
# announcement: "OL2N", version, instance 32, number 8, hash of the batch before 32, root before 32, root after 32, length 4, batch
A_INSTANCE, A_NUMBER, A_PREV_HASH, A_PREV_ROOT, A_POST_ROOT, A_LENGTH, A_BATCH = 5, 37, 45, 77, 109, 141, 145


class Party:
    def __init__(self, n):
        self.key = ECKey()
        self.key.set(bytes([0x4c]) + bytes(30) + bytes([n]), compressed=True)
        self.pub = self.key.get_pubkey().get_bytes()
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


class OLayer2Network(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 4
        self.setup_clean_chain = True
        self.extra_args = [["-olayer2prototype=1"], FOLLOWER_ARGS, FOLLOWER_ARGS, []]

    def carry(self, followers=None):
        """The carrier: waiting operations to the maker, then the batches each follower misses, in order."""
        maker = self.nodes[0]
        followers = self.nodes[1:3] if followers is None else followers
        for f in followers:
            for op in f.l2getpending()["operations"]:
                try:
                    maker.l2submit(op)
                except JSONRPCException as e:
                    assert "already known" in e.error["message"], e.error
        top = maker.l2getstate()["batch_count"]
        for f in followers:
            for n in range(f.l2getstate()["batch_count"] + 1, top + 1):
                got = f.l2receivebatch(maker.l2getbatch(n)["announcement"])
                assert_equal((got["result"], got["batch"]), ("applied", n))

    def view(self, node):
        state = node.l2getstate()
        accounts = [node.l2getaccount(p.hex) for p in self.parties]
        return state["batch_count"], state["root"], state["last_batch_hash"], state["rates"], accounts

    def assert_same(self, nodes=None):
        nodes = self.nodes[0:3] if nodes is None else nodes
        for n in nodes[1:]:
            assert_equal(self.view(n), self.view(nodes[0]))

    def run_test(self):
        maker, f1, f2, plain_node = self.nodes
        wallet, merchant, converter = Party(1), Party(2), Party(3)
        self.parties = [wallet, merchant, converter]

        self.log.info("Roles: one maker, two followers; a node without the option knows the commands and answers none")
        state = maker.l2getstate()
        instance = bytes.fromhex(state["instance"])
        assert_equal((state["role"], state["maker"], state["in_step"], state["refusals"]), ("maker", "", True, 0))
        for f in (f1, f2):
            state = f.l2getstate()
            assert_equal((state["role"], state["maker"], state["in_step"], state["refusals"], state["batch_count"], state["last_batch_hash"]),
                         ("follower", "node 0 of this test", True, 0, 0, ""))
            assert_equal(state["last_refusal"], {"reason": "", "batch": 0, "batch_hash": ""})
            assert_equal(state["instance"], instance.hex())
        for name in NEW_COMMANDS:
            assert plain_node.help(name).startswith(name)
        assert_raises_rpc_error(-1, "The Layer 2 prototype is off", plain_node.l2getbatch, 1)
        assert_raises_rpc_error(-1, "The Layer 2 prototype is off", plain_node.l2receivebatch, "00")
        assert_raises_rpc_error(-1, "The Layer 2 prototype is off", plain_node.l2getpending)

        self.log.info("A follower makes no batch and sets no rates; the maker takes no batch")
        rates = [{"currency": USD, "num": 100, "den": 1}, {"currency": EUR, "num": 110, "den": 1}]
        assert_raises_rpc_error(-1, "only the batch maker does this (batch maker: node 0 of this test)", f1.l2makebatch)
        assert_raises_rpc_error(-1, "only the batch maker does this", f1.l2setrates, rates)
        assert_equal(maker.l2setrates(rates), {"rates": 2})
        assert_raises_rpc_error(-8, "holds no batch 1", maker.l2getbatch, 1)

        self.log.info("Batch 1: a deposit handed to a follower, the rest to the maker")
        dep_hex = signed(instance, wallet, op_body(DEPOSIT, wallet.account, 0, USD, 5000))
        dep_id = f1.l2submit(dep_hex)["operation_id"]
        assert_equal(f1.l2getpending(), {"operations": [dep_hex]})
        assert_equal(f1.l2getoperation(dep_id)["state"], "queued")
        assert_equal(maker.l2getoperation(dep_id)["state"], "unknown")  # nothing travels by itself
        maker.l2submit(signed(instance, converter, op_body(DEPOSIT, converter.account, 0, EUR, 4000)))
        maker.l2submit(signed(instance, converter, op_body(SET_CONVERTER, converter.account, 1, flag=1)))
        self.carry()  # the follower's operation reaches the maker; no batch yet
        assert_equal(maker.l2getstate()["queued"], 3)
        made = maker.l2makebatch()
        assert_equal((made["batch"], made["operations"], made["applied"]), (1, 3, 3))
        assert_raises_rpc_error(-1, "it takes no batch from anyone", maker.l2receivebatch, maker.l2getbatch(1)["announcement"])
        self.carry()
        self.assert_same()
        assert_equal(f1.l2getstate()["root"], made["root"])
        assert_equal(f1.l2getpending(), {"operations": []})
        assert_equal(f1.l2getoperation(dep_id), {"operation_id": dep_id, "state": "applied", "batch": 1, "position": 2, "status": "ok"})
        assert_equal(f2.l2getstate()["rates"], rates)  # a follower's rates are the batch's
        assert_equal(f2.l2receivebatch(maker.l2getbatch(1)["announcement"])["result"], "already_held")
        assert_equal(f2.l2getstate()["refusals"], 0)

        self.log.info("Batch 2: the merchant asks on follower 2, the wallet pays through follower 1")
        request = f2.l2createpaymentrequest(merchant.hex, USD, 300, "order 1")
        pay_hex = signed(instance, wallet, op_body(PAY, wallet.account, 1, USD, 300, to=merchant.account, reference=bytes.fromhex(request["request_id"])))
        pay_id = f1.l2submit(pay_hex)["operation_id"]
        self.carry()
        assert_equal(maker.l2makebatch()["applied"], 1)
        self.carry()
        self.assert_same()
        paid = f2.l2getpaymentrequest(request["request_id"])
        assert_equal((paid["paid"], paid["batch"], paid["operation_id"], paid["received"]), (True, 2, pay_id, 300))

        self.log.info("Batch 3: a payment with a conversion, handed to the maker")
        conv_hex = signed(instance, wallet, op_body(PAY_CONVERT, wallet.account, 2, USD, 1000, to=merchant.account, converter=converter.account,
                                                    recv_currency=EUR, recv_amount=909))
        maker.l2submit(conv_hex)
        assert_equal(maker.l2makebatch()["applied"], 1)
        self.carry()
        self.assert_same()
        assert_equal({b["currency"]: b["amount"] for b in f2.l2getaccount(merchant.hex)["balances"]}, {USD: 300, EUR: 909})
        assert_equal({b["currency"]: b["amount"] for b in f1.l2getaccount(converter.hex)["balances"]}, {USD: 1000, EUR: 3091})

        self.log.info("Batches 4 and 5 reach follower 1 only; follower 2 is fed altered, skipped and foreign batches and refuses each")
        pay4_hex = signed(instance, wallet, op_body(PAY, wallet.account, 3, USD, 10, to=merchant.account))
        maker.l2submit(pay4_hex)
        assert_equal(maker.l2makebatch()["batch"], 4)
        maker.l2submit(signed(instance, wallet, op_body(PAY, wallet.account, 4, USD, 20, to=merchant.account)))
        assert_equal(maker.l2makebatch()["batch"], 5)
        self.carry(followers=[f1])
        self.assert_same([maker, f1])
        good = f2.l2getstate()
        assert_equal(good["batch_count"], 3)
        ann4 = bytes.fromhex(maker.l2getbatch(4)["announcement"])
        assert_equal(ann4[:4], b"OL2N")
        assert_equal(ann4[A_INSTANCE:A_NUMBER], instance)
        assert_equal(struct.unpack("<Q", ann4[A_NUMBER:A_PREV_HASH])[0], 4)
        assert_equal(ann4[A_PREV_HASH:A_PREV_ROOT].hex(), good["last_batch_hash"])
        assert_equal(ann4[A_PREV_ROOT:A_POST_ROOT].hex(), good["root"])
        assert_equal(struct.unpack("<I", ann4[A_LENGTH:A_BATCH])[0], len(ann4) - A_BATCH)
        refusals = 0

        def refused(announcement, reason, number):
            nonlocal refusals
            refusals += 1
            assert_raises_rpc_error(-26, "Batch refused (%s)" % reason, f2.l2receivebatch, announcement.hex())
            now = f2.l2getstate()
            assert_equal((now["batch_count"], now["root"], now["in_step"], now["refusals"]), (3, good["root"], False, refusals))
            assert_equal((now["last_refusal"]["reason"], now["last_refusal"]["batch"]), (reason, number))
            return now

        at = ann4.find(bytes.fromhex(pay4_hex))
        assert at > A_BATCH
        altered = bytearray(ann4)
        altered[at + 101] ^= 1  # the low byte of the amount the wallet signed
        now = refused(altered, "batch_refused", 4)
        assert_equal(now["last_refusal"]["batch_hash"], hashlib.sha256(bytes(altered[A_BATCH:])).hexdigest())
        altered = bytearray(ann4)
        altered[A_POST_ROOT] ^= 1  # the batch as made, announced with another root after
        refused(altered, "root_mismatch", 4)
        altered = bytearray(ann4)
        altered[A_PREV_HASH] ^= 1
        refused(altered, "wrong_previous_batch", 4)
        altered = bytearray(ann4)
        altered[A_INSTANCE] ^= 1  # another instance
        refused(altered, "wrong_instance", 4)
        altered = bytearray(ann4)
        altered[A_NUMBER] = 6  # the envelope says 6, the batch says 4
        refused(altered, "inconsistent", 6)
        refused(ann4 + b"\x00", "malformed", 0)
        refused(ann4[:-1], "malformed", 0)
        refused(bytes.fromhex(maker.l2getbatch(5)["announcement"]), "gap", 5)  # batch 4 skipped
        assert_equal(f2.l2receivebatch(maker.l2getbatch(2)["announcement"])["result"], "already_held")  # a replay
        assert_equal(f2.l2getstate()["refusals"], refusals)
        assert_equal(self.view(f2)[4], [f2.l2getaccount(p.hex) for p in self.parties])
        assert_equal({b["currency"]: b["amount"] for b in f2.l2getaccount(merchant.hex)["balances"]}, {USD: 300, EUR: 909})
        assert_equal(f1.l2getstate()["refusals"], 0)  # the other follower went on

        self.log.info("Follower 2 catches up from follower 1 (the same bytes as the maker's) and is in step again")
        for n in (4, 5):
            ann = f1.l2getbatch(n)["announcement"]
            assert_equal(ann, maker.l2getbatch(n)["announcement"])
            assert_equal(f2.l2receivebatch(ann)["result"], "applied")
        self.assert_same()
        assert_equal(f2.l2getstate()["in_step"], True)

        self.log.info("Follower 1 is restarted while the maker goes on: it replays its log, then catches up")
        before = self.view(f1)
        self.stop_node(1)
        maker.l2submit(signed(instance, wallet, op_body(PAY, wallet.account, 5, USD, 30, to=merchant.account)))
        assert_equal(maker.l2makebatch()["batch"], 6)
        self.carry(followers=[f2])
        self.start_node(1, extra_args=FOLLOWER_ARGS)
        assert_equal(self.view(f1), before)
        assert_equal(f1.l2getstate()["role"], "follower")
        self.carry()
        self.assert_same()
        assert_equal(maker.l2getstate()["batch_count"], 6)
        assert_equal({b["currency"]: b["amount"] for b in f1.l2getaccount(merchant.hex)["balances"]}, {USD: 360, EUR: 909})

        self.log.info("The maker is restarted: it still holds every batch for a follower that asks")
        first = maker.l2getbatch(1)["announcement"]
        self.restart_node(0, extra_args=["-olayer2prototype=1"])
        assert_equal(maker.l2getbatch(1)["announcement"], first)
        self.assert_same()

        self.log.info("An unknown role is refused at start")
        self.stop_node(2)
        self.nodes[2].assert_start_raises_init_error(extra_args=["-olayer2prototype=1", "-olayer2role=both"],
                                                     expected_msg='Error: -olayer2role must be "maker" or "follower".')


if __name__ == '__main__':
    OLayer2Network(__file__).main()
