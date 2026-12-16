#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The four O commands that sign (user verification, water price, exchange rate, validation).

Each command must return a transaction whose data carries a public key of the calling wallet and a
signature of that key over the hash the node computes for the data. The signature is checked here
with the test framework's own ECDSA code, not with the node. Also checked: a public key of another
wallet, a wallet without private keys and a locked wallet each get a clear error.

The transactions are not broadcast: what the node makes of them is the subject of the flow tests.
"""
import hashlib
import json

from test_framework.address import key_to_p2pkh
from test_framework.key import ECPubKey
from test_framework.script import CScript
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

NOT_HELD = "does not hold the private key"


class Reader:
    def __init__(self, data):
        self.data, self.pos = data, 0

    def take(self, n):
        assert self.pos + n <= len(self.data), "payload shorter than its fields"
        out = self.data[self.pos:self.pos + n]
        self.pos += n
        return out

    def size(self):
        first = self.take(1)[0]
        if first < 253:
            return first
        return int.from_bytes(self.take({253: 2, 254: 4, 255: 8}[first]), "little")

    def var(self):
        return self.take(self.size())

    def key(self):
        """An O public key: algorithm byte, then the key bytes. Returns the key bytes."""
        assert_equal(self.take(1)[0], 0x01)   # secp256k1, the only algorithm defined
        return self.var()


def payload_of(node, tx_hex):
    """The serialized O data: the last data push of the transaction's data output."""
    script = bytes.fromhex(node.decoderawtransaction(tx_hex)["vout"][0]["scriptPubKey"]["hex"])
    pushes = [data for (_, data, _) in CScript(script).raw_iter() if data]
    assert_equal(pushes[0], b"OBLK")
    return pushes[-1]


def user_verification(payload):
    r = Reader(payload)
    for _ in range(5):          # user id, provider, country, birth currency, verification data
        r.var()
    signed = r.data[:r.pos]
    r.var()                     # provider signature: not part of what the user signs
    start = r.pos
    r.take(16)                  # timestamp, expiration
    pubkey = r.key()
    signed += r.data[start:r.pos]
    sig = r.var()
    assert_equal(r.pos, len(payload))
    return pubkey, signed, sig


def water_price(payload):
    r = Reader(payload)
    r.var(); r.take(8 + 8 + 1)  # currency, price, container quantity, container unit
    pubkey = r.key()
    r.take(8 + 32); r.var(); r.var()   # timestamp, invitation id, proof type, proof data
    return pubkey, r.data[:r.pos], r.var()


def exchange_rate(payload):
    r = Reader(payload)
    r.var(); r.var(); r.take(8)        # from, to, rate
    pubkey = r.key()
    r.take(8 + 32); r.var()            # timestamp, invitation id, proof data
    return pubkey, r.data[:r.pos], r.var()


def validation(payload):
    r = Reader(payload)
    r.take(32 + 1)                     # measurement id, measurement type
    pubkey = r.key()
    r.take(1 + 8); r.var()             # result, timestamp, notes
    return pubkey, r.data[:r.pos], r.var()


class OSigningCommandsTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        # the O commands return fields their documentation does not declare
        self.extra_args = [["-rpcdoccheck=0"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def check_signed(self, wallet, what, answer, parse, expect_pubkey=None):
        node = self.nodes[0]
        # What comes back is not funded and not signed. The note said "Use sendrawtransaction to
        # broadcast"; the node refuses it as it is.
        assert_equal(len(node.decoderawtransaction(answer["tx_hex"])["vin"]), 0)
        assert_raises_rpc_error(-22, "TX decode failed", node.sendrawtransaction, answer["tx_hex"])
        for word in ("not funded", "not signed", "fundrawtransaction", "signrawtransactionwithwallet", "sendrawtransaction"):
            assert word in answer["note"], f"{what}: the note does not say '{word}': {answer['note']}"
        pubkey, signed, sig = parse(payload_of(node, answer["tx_hex"]))
        if expect_pubkey is not None:
            assert_equal(pubkey.hex(), expect_pubkey)
        info = wallet.getaddressinfo(key_to_p2pkh(pubkey))
        assert info["ismine"], f"{what}: the public key in the data is not a key of the calling wallet"
        digest = hashlib.sha256(hashlib.sha256(signed).digest()).digest()
        key = ECPubKey()
        key.set(pubkey)
        assert key.is_valid, f"{what}: public key in the data is not valid"
        assert len(sig) > 0, f"{what}: empty signature"
        assert key.verify_ecdsa(sig, digest), f"{what}: the signature does not verify under the public key in the data"
        # the same signature must not verify over other data
        other = hashlib.sha256(hashlib.sha256(signed + b"\x00").digest()).digest()
        assert not key.verify_ecdsa(sig, other)
        self.log.info(f"{what}: signature of {len(sig)} bytes verifies under {pubkey.hex()[:16]}...")
        return pubkey

    def run_test(self):
        node = self.nodes[0]
        w = node.get_wallet_rpc(self.default_wallet_name)
        user = ["user-0001", "brightid", "USA", "OUSD", json.dumps({"score": 95}), "ab" * 64]
        water = ["USD", "1500000", "a1" * 32, "url", "https://example.org/water-1l"]
        rate = ["OUSD", "USD", "1500000", "b2" * 32, "https://example.org/ousd-usd"]
        valid = ["c3" * 32, "water_price", True, "source page checked"]

        self.log.info("Each command signs with a key of the calling wallet")
        self.check_signed(w, "user verification", w.submituserverificationtx(*user), user_verification)
        self.check_signed(w, "water price", w.submitwaterpricetx(*water), water_price)
        self.check_signed(w, "exchange rate", w.submitexchangeratetx(*rate), exchange_rate)
        self.check_signed(w, "validation", w.submitvalidationtx(*valid), validation)

        self.log.info("User verification for a public key the caller names: the wallet must hold it")
        own = w.getaddressinfo(w.getnewaddress("", "legacy"))["pubkey"]
        self.check_signed(w, "user verification, named key", w.submituserverificationtx(*user, 0, own),
                          user_verification, expect_pubkey=own)
        node.createwallet(wallet_name="other")
        other = node.get_wallet_rpc("other")
        foreign = other.getaddressinfo(other.getnewaddress("", "legacy"))["pubkey"]
        assert_raises_rpc_error(-4, NOT_HELD, w.submituserverificationtx, *user, 0, foreign)

        self.log.info("A wallet without private keys cannot sign")
        node.createwallet(wallet_name="watch", disable_private_keys=True)
        watch = node.get_wallet_rpc("watch")
        assert_raises_rpc_error(-4, NOT_HELD, watch.submituserverificationtx, *user, 0, own)

        self.log.info("A locked wallet is asked for its passphrase, and signs once unlocked")
        node.createwallet(wallet_name="locked", passphrase="test passphrase")
        locked = node.get_wallet_rpc("locked")
        for command, args in ((locked.submituserverificationtx, user), (locked.submitwaterpricetx, water),
                              (locked.submitexchangeratetx, rate), (locked.submitvalidationtx, valid)):
            assert_raises_rpc_error(-13, "Please enter the wallet passphrase", command, *args)
        locked.walletpassphrase("test passphrase", 60)
        self.check_signed(locked, "water price, unlocked wallet", locked.submitwaterpricetx(*water), water_price)


if __name__ == '__main__':
    OSigningCommandsTest(__file__).main()
