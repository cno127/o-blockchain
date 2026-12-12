#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The three commands that wrote monetary state by hand are gone.

initializeexchangerates, updatecoinsupply and updateusercount each changed the
exchange rates, the coin supply or the user count of the one node that received
the command, outside any block. They are removed (issue #5): the node must not
know them and must answer "Method not found". The commands that only read the
same state stay.
"""
from test_framework.authproxy import JSONRPCException
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_raises_rpc_error

REMOVED = {
    "initializeexchangerates": [],
    "updatecoinsupply": ["OUSD", "1000000"],
    "updateusercount": ["OUSD", 5000],
}
KEPT = ["getexchangeratestatus", "getexchangeratestatistics", "getreadinessstatus", "getreadinessstatistics"]


class OStateCommandsRemovedTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def run_test(self):
        node = self.nodes[0]
        for name, args in REMOVED.items():
            self.log.info(f"{name}: unknown to help, not callable")
            assert not self.known_to_help(name), f"{name} is still known to help"
            assert_raises_rpc_error(-32601, "Method not found", getattr(node, name), *args)
        for name in KEPT:
            assert self.known_to_help(name), f"{name} (read only) is no longer a command"

    def known_to_help(self, name):
        """True when the node has a command of this name. An O command whose own
        help text cannot be rendered still counts: only "unknown command" means absent."""
        try:
            return "help: unknown command" not in self.nodes[0].help(name)
        except JSONRPCException:
            return True


if __name__ == '__main__':
    OStateCommandsRemovedTest(__file__).main()
