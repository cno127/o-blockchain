#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The identity provider of a TEST network (issue #55).

A user verification carries the approval of an identity provider: a signature
under a hybrid key (secp256k1 ECDSA and ML-DSA-44, both over the same 32-byte
hash). The node only verifies; nothing in it can make such a key or such a
signature. This module does, for test networks: the node is started with
`-otestidentityprovider=<id>:<public key>` and whoever holds the secret signs
the approvals.

Needs the python package `cryptography`, version 45 or later (ML-DSA-44).

It is test equipment. The secret is two 32-byte values kept in a small JSON
file, unencrypted.
"""

import hashlib
import json
import os
import struct

ALG_SECP256K1 = 0x01
ALG_HYBRID = 0x02
MLDSA_CONTEXT = b"O hybrid signature v1"
SECP256K1_ORDER = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFEBAAEDCE6AF48A03BBFD25E8CD0364141


def available():
    """Can this python sign as a provider? (False: the package is missing or too old.)"""
    try:
        from cryptography.hazmat.primitives.asymmetric import mldsa  # noqa: F401
        return hasattr(mldsa, "MLDSA44PrivateKey")
    except Exception:
        return False


def _compact_size(n):
    if n < 253:
        return bytes([n])
    if n <= 0xFFFF:
        return b"\xfd" + struct.pack("<H", n)
    if n <= 0xFFFFFFFF:
        return b"\xfe" + struct.pack("<I", n)
    return b"\xff" + struct.pack("<Q", n)


def _var_bytes(b):
    return _compact_size(len(b)) + b


def verification_hash(user_id, identity_provider, country_code, birth_currency, verification_data,
                      timestamp, expiration, o_pubkey_hex):
    """The 32 bytes both the provider and the user sign: CUserVerificationData::GetHash().

    The fields in the node's own byte layout (texts and the key with their length in front,
    the two times as 8-byte little-endian integers), hashed twice with SHA-256."""
    pubkey = bytes.fromhex(o_pubkey_hex)
    if len(pubkey) != 33 or pubkey[0] not in (2, 3):
        raise ValueError("the user's public key must be a 33-byte compressed secp256k1 key")
    blob = b"".join(_var_bytes(s.encode("utf-8")) for s in (user_id, identity_provider, country_code, birth_currency, verification_data))
    blob += struct.pack("<q", int(timestamp)) + struct.pack("<q", int(expiration))
    blob += bytes([ALG_SECP256K1]) + _var_bytes(pubkey)
    return hashlib.sha256(hashlib.sha256(blob).digest()).digest()


class TestProvider:
    """A hybrid provider key and what is done with it."""

    def __init__(self, provider_id, ecdsa_secret, mldsa_seed):
        from cryptography.hazmat.primitives.asymmetric import ec, mldsa
        if len(ecdsa_secret) != 32 or len(mldsa_seed) != 32:
            raise ValueError("both secrets are 32 bytes")
        number = int.from_bytes(ecdsa_secret, "big")
        if not 0 < number < SECP256K1_ORDER:
            raise ValueError("not a secp256k1 secret")
        self.provider_id = provider_id
        self._ecdsa_secret = ecdsa_secret
        self._mldsa_seed = mldsa_seed
        self._ecdsa = ec.derive_private_key(number, ec.SECP256K1())
        self._mldsa = mldsa.MLDSA44PrivateKey.from_seed_bytes(mldsa_seed)

    @classmethod
    def generate(cls, provider_id):
        while True:
            secret = os.urandom(32)
            if 0 < int.from_bytes(secret, "big") < SECP256K1_ORDER:
                return cls(provider_id, secret, os.urandom(32))

    @classmethod
    def load(cls, path):
        with open(path, encoding="utf-8") as f:
            d = json.load(f)
        return cls(d["id"], bytes.fromhex(d["secp256k1_secret"]), bytes.fromhex(d["mldsa44_seed"]))

    def save(self, path):
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump({"id": self.provider_id, "secp256k1_secret": self._ecdsa_secret.hex(),
                       "mldsa44_seed": self._mldsa_seed.hex(), "public_key": self.public_key_hex(),
                       "note": "TEST NETWORK ONLY. Whoever reads this file can verify anybody on that network."}, f, indent=1)
            f.write("\n")

    def public_key_hex(self):
        """33-byte compressed secp256k1 key, then the 1,312-byte ML-DSA-44 key."""
        from cryptography.hazmat.primitives import serialization
        compressed = self._ecdsa.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.CompressedPoint)
        return (compressed + self._mldsa.public_key().public_bytes_raw()).hex()

    def node_option(self):
        """What every node of the test network is started with."""
        return f"-otestidentityprovider={self.provider_id}:{self.public_key_hex()}"

    def sign_hash(self, hash32):
        """DER ECDSA signature, then the 2,420-byte ML-DSA-44 signature, both over the same 32 bytes."""
        from cryptography.hazmat.primitives import hashes
        from cryptography.hazmat.primitives.asymmetric import ec, utils
        if len(hash32) != 32:
            raise ValueError("a 32-byte hash is signed")
        der = self._ecdsa.sign(hash32, ec.ECDSA(utils.Prehashed(hashes.SHA256())))
        r, s = utils.decode_dss_signature(der)
        if s > SECP256K1_ORDER // 2:  # the form the node's own signatures have
            der = utils.encode_dss_signature(r, SECP256K1_ORDER - s)
        return der + self._mldsa.sign(hash32, MLDSA_CONTEXT)

    def approve(self, user_id, country_code, birth_currency, verification_data, timestamp, expiration, o_pubkey_hex):
        """The provider's signature for one user, in hexadecimal: the `provider_signature` of
        `submituserverificationtx`, to be submitted with the same fields, timestamp and public key."""
        return self.sign_hash(verification_hash(user_id, self.provider_id, country_code, birth_currency, verification_data,
                                                timestamp, expiration, o_pubkey_hex)).hex()
