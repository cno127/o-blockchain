#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""A node stores no measurement invitation a peer sends it.

Invitations are part of what every node must agree on: checking a block reads
them. They come from blocks only. A "measureinv" message from a peer used to be
written, unchecked, into that same database (two-model review, 13 December
2026): any peer could give one node invitations the others do not have.
"""
import struct

from test_framework.messages import ser_compact_size, ser_string
from test_framework.p2p import P2PInterface
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

NO_DOC_CHECK = ["-rpcdoccheck=0"]


class msg_measureinv:
    """CMeasureInv: a list of OMeasurement::MeasurementInvite, written as the node serializes it."""
    msgtype = b"measureinv"

    def __init__(self, invites):
        self.invites = invites

    def serialize(self):
        out = ser_compact_size(len(self.invites))
        for invite_id, pubkey, kind, currency, created, expires, height in self.invites:
            out += invite_id                      # uint256
            out += ser_string(pubkey)             # CPubKey: length, bytes
            out += struct.pack("<B", kind)        # 0 = water price
            out += ser_string(currency.encode())
            out += struct.pack("<qq", created, expires)
            out += struct.pack("<??", False, False)   # is_used, is_expired
            out += struct.pack("<i", height)
        return out

    def __repr__(self):
        return f"msg_measureinv({len(self.invites)} invitations)"


class OPeerInvitations(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [NO_DOC_CHECK]

    def run_test(self):
        node = self.nodes[0]
        assert_equal(node.getmeasurementstatistics()["total_invites"], 0)

        self.log.info("A peer sends three invitations, written as the node itself would write them")
        pubkey = bytes.fromhex("02" + "11" * 32)
        far = 4102444800  # 1 January 2100
        invites = [(bytes([i + 1]) * 32, pubkey, 0, "USD", 1700000000, far, 1) for i in range(3)]
        peer = node.add_p2p_connection(P2PInterface())
        peer.send_and_ping(msg_measureinv(invites))

        self.log.info("The node stored none of them, and the peer is still connected")
        assert_equal(node.getmeasurementstatistics()["total_invites"], 0)
        assert peer.is_connected

        self.log.info("Still none after a restart")
        self.restart_node(0, extra_args=NO_DOC_CHECK)
        assert_equal(self.nodes[0].getmeasurementstatistics()["total_invites"], 0)


if __name__ == "__main__":
    OPeerInvitations(__file__).main()
