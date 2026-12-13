#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The node has no command that answers with a constant claim of completeness.

"getstabilizationintegrationstatus" returned four constant "true" flags and the
word FULLY_INTEGRATED, whatever the state of the code (two-model review, 13
December 2026). It is removed. A command of the same file that does read the
node is still there, so that this check cannot pass on an empty answer.
"""
from test_framework.test_framework import BitcoinTestFramework


class ONoStatusClaim(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [["-rpcdoccheck=0"]]

    def run_test(self):
        node = self.nodes[0]
        gone = "getstabilizationintegrationstatus"
        kept = "getstabilizationconsensusstats"
        assert "help: unknown command" in node.help(gone), node.help(gone)[:80]
        assert node.help(kept).startswith(kept), node.help(kept)[:80]


if __name__ == "__main__":
    ONoStatusClaim(__file__).main()
