#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Nobody invites (issue #16, decided 13 December 2026).

The people asked to measure are drawn by each block from the eligible users.

1. An invitation carried by an ordinary transaction is mined like any
   transaction, and is not stored: the node says so in its log and counts no
   invitation.
2. No command builds such a transaction: "submitinvitetx" is removed. A command
   of the same file is still there, so that this check cannot pass on an empty
   answer.
"""
from test_framework.messages import CTxOut
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal
from test_framework.wallet import MiniWallet

from o_flow import invitation_script_hex, parse_invitation_script


class ONobodyInvites(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [["-rpcdoccheck=0"]]

    def run_test(self):
        node = self.nodes[0]
        wallet = MiniWallet(node)
        self.generate(wallet, 1)
        self.generate(node, 100)

        self.log.info("An invitation written by hand, as the node writes one")
        fields = {
            "invite_id": "a1" * 32,
            "user": "02" + "11" * 32,
            "kind": 2,
            "currency": "USD",
            "created_at": 1800000000,
            "expires_at": 1800086400,
        }
        script = invitation_script_hex(**fields)
        read_back = parse_invitation_script(script)
        assert_equal(read_back["id"], fields["invite_id"])
        assert_equal(read_back["user"], fields["user"])
        assert_equal((read_back["kind"], read_back["currency"]), (2, "USD"))
        assert_equal((read_back["created_at"], read_back["expires_at"]), (1800000000, 1800086400))

        self.log.info("Carried by an ordinary transaction and mined: not stored")
        tx = wallet.create_self_transfer()["tx"]
        tx.vout.append(CTxOut(0, bytes.fromhex(script)))
        assert_equal(node.getmeasurementstatistics()["total_invites"], 0)
        # The log line shows the node read the output as an invitation: the count below is not 0 for another reason.
        with node.assert_debug_log(["an invitation carried by a transaction is not accepted"]):
            block = self.generateblock(node, output=wallet.get_address(), transactions=[tx.serialize().hex()])
        assert_equal(len(node.getblock(block["hash"])["tx"]), 2)
        assert_equal(node.getmeasurementstatistics()["total_invites"], 0)
        assert_equal(len(node.getactiveinvites()), 0)

        self.log.info("No command builds an invitation transaction")
        gone = "submitinvitetx"
        kept = "submitwaterpricetx"
        assert node.help(kept).startswith(kept), node.help(kept)[:80]
        assert "help: unknown command" in node.help(gone), node.help(gone)[:80]


if __name__ == "__main__":
    ONobodyInvites(__file__).main()
