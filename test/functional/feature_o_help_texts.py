#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The help of a command says what the node does.

The help of "submituserverificationtx" said that an expiration of zero never
ends. The node gives such a verification one year, and that is the rule
(decided on 15 December 2026). Found by the independent review of 13 December
2026.
"""
from test_framework.test_framework import BitcoinTestFramework


class OHelpTexts(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [["-rpcdoccheck=0"]]

    def run_test(self):
        node = self.nodes[0]
        text = node.help("submituserverificationtx")
        assert text.startswith("submituserverificationtx"), text[:80]
        line = [l for l in text.splitlines() if l.lstrip().startswith("7. expiration")]
        assert len(line) == 1, line
        self.log.info(line[0].strip())
        assert "never" not in line[0], line[0]
        assert "one year" in line[0], line[0]
        # The four commands give back a transaction that is not funded and not signed, and say so.
        for command in ("submituserverificationtx", "submitwaterpricetx", "submitexchangeratetx", "submitvalidationtx"):
            text = node.help(command)
            assert text.startswith(command), text[:80]
            assert "for broadcasting" not in text, command
            assert "not funded and not signed" in text, command


if __name__ == "__main__":
    OHelpTexts(__file__).main()
