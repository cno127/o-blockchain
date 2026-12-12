#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The start-up option -otestidentityprovider (issue #55), on the real node.

A test network node accepts the identity provider keys given at start-up; the
main network refuses the option; a badly written option stops the node with a
reason. What an approval signed with such a key does is checked in the unit
suite o_test_identity_provider_tests and, between two nodes, in
feature_o_flow_measurement.py.

No signature is made here: the key is the one of the unit test fixture.
"""
import os
import re
import subprocess
import tempfile

from test_framework.test_framework import BitcoinTestFramework
from test_framework.test_node import ErrorMatch
from test_framework.util import assert_equal


class OTestIdentityProviderOption(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def fixture_key(self):
        path = os.path.join(self.config["environment"]["SRCDIR"], "src", "test", "o_test_identity_provider_vectors.h")
        with open(path, encoding="utf-8") as f:
            text = f.read()
        block = re.search(r"O_TESTIDP_PROVIDER_KEY =\n((?:\s+\"[0-9a-f]+\"\n?)+);", text).group(1)
        key = "".join(re.findall(r"\"([0-9a-f]+)\"", block))
        assert_equal(len(key), 2 * 1345)
        return key

    def run_test(self):
        node = self.nodes[0]
        key = self.fixture_key()
        option = f"-otestidentityprovider=testnet-operator:{key}"

        self.log.info("A test network node starts with the option and says which provider it accepts")
        self.restart_node(0, extra_args=[option])
        assert_equal(node.getblockcount(), 0)
        with open(node.debug_log_path, encoding="utf-8", errors="replace") as f:
            log = f.read()
        assert "Launch provider testnet-operator" in log, "the node did not register the provider"
        self.generate(node, 1)  # and still works

        self.log.info("Two providers")
        self.restart_node(0, extra_args=[option, f"-otestidentityprovider=second-one:{key}"])
        assert_equal(node.getblockcount(), 1)
        self.stop_node(0)

        self.log.info("A badly written option stops the node with a reason")
        for bad, reason in (
            (f"-otestidentityprovider={key}", "expected <id>:<key in hexadecimal>"),
            (f"-otestidentityprovider=Test Operator:{key}", "may hold only a-z, 0-9"),
            (f"-otestidentityprovider=testnet-operator:{key[:-2]}", "is not a hybrid key"),
            (f"-otestidentityprovider=testnet-operator:{key[:66]}", "is not a hybrid key"),
            ("-otestidentityprovider=testnet-operator:zz", "is not hexadecimal"),
        ):
            node.assert_start_raises_init_error(extra_args=[bad], expected_msg=re.escape(reason), match=ErrorMatch.PARTIAL_REGEX)
        node.assert_start_raises_init_error(extra_args=[option, option], expected_msg="given twice", match=ErrorMatch.PARTIAL_REGEX)

        self.log.info("The main network refuses the option")
        bitcoind = os.path.join(self.config["environment"]["BUILDDIR"], "bin", "bitcoind")
        with tempfile.TemporaryDirectory(dir=self.options.tmpdir) as datadir:
            run = subprocess.run([bitcoind, f"-datadir={datadir}", "-chain=main", "-listen=0", "-connect=0", "-server=0", option],
                                 capture_output=True, text=True, timeout=120)
        assert run.returncode != 0, "a main network node started with a test identity provider"
        assert "test networks only" in run.stderr, f"unexpected message: {run.stderr[:300]}"

        self.log.info("Without the option the node starts as before")
        self.start_node(0)
        assert_equal(node.getblockcount(), 1)


if __name__ == "__main__":
    OTestIdentityProviderOption(__file__).main()
