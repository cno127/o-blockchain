#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The gateway of the O test network (contrib/o-testnet/gateway.py) in front of
a node that runs the Layer 2 prototype.

A tester redeems an invitation, takes test credits, pays a merchant's request;
the gateway asks the node for the batches itself. Everything the gateway must
refuse is tried: no token, a used code, another account's operation, test
credits above the limit, a conversion, too many operations, a path outside the
served folder. This test holds the keys; the gateway and the node hold none.
"""
import hashlib
import http.client
import json
import os
import socket
import struct
import subprocess
import sys

from test_framework.key import ECKey
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

DEPOSIT, WITHDRAW, PAY, PAY_CONVERT, SET_CONVERTER = 1, 2, 3, 4, 5
USD, EUR = 1, 2
ZERO = bytes(32)
FORMAT_VERSION = 3
GATEWAY = os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "..", "contrib", "o-testnet", "gateway.py")
DEPOSIT_LIMIT = 70000
SUBMITS_PER_MINUTE = 40


class Party:
    def __init__(self, n):
        self.key = ECKey()
        self.key.set(bytes([0x4d]) + bytes(30) + bytes([n]), compressed=True)
        self.pub = self.key.get_pubkey().get_bytes()
        self.account = hashlib.sha256(bytes([1, 33]) + self.pub).digest()
        self.hex = self.account.hex()
        self.token = None
        self.nonce = 0

    def op(self, instance, kind, **f):
        body = (bytes([kind]) + self.account + f.get("to", ZERO) + f.get("converter", ZERO)
                + struct.pack("<IqIqQB", f.get("currency", 0), f.get("amount", 0), f.get("recv_currency", 0), f.get("recv_amount", 0),
                              f.get("nonce", self.nonce), f.get("flag", 0)) + f.get("reference", ZERO))
        digest = hashlib.sha256(b"OL2O" + bytes([FORMAT_VERSION]) + instance + body).digest()
        sig = self.key.sign_ecdsa(digest, low_s=True, rfc6979=True)
        return (body + bytes([1]) + struct.pack("<H", len(self.pub)) + self.pub + struct.pack("<H", len(sig)) + sig).hex()


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class OTestnetGateway(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [["-olayer2prototype=1"]]

    def http(self, method, path, body=None, token=None, raw=None):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        headers = {}
        if token:
            headers["Authorization"] = "Bearer " + token
        data = raw if raw is not None else (json.dumps(body).encode() if body is not None else None)
        conn.request(method, path, data, headers)
        resp = conn.getresponse()
        text = resp.read()
        conn.close()
        try:
            return resp.status, json.loads(text)
        except ValueError:
            return resp.status, text

    def ok(self, method, path, body=None, token=None):
        status, answer = self.http(method, path, body, token)
        assert_equal((status, None), (200, answer.get("error") if isinstance(answer, dict) else None))
        return answer

    def refused(self, status, error, method, path, body=None, token=None, raw=None):
        got, answer = self.http(method, path, body, token, raw)
        assert_equal((got, answer.get("error") if isinstance(answer, dict) else answer), (status, error))

    def invite(self, *args):
        out = subprocess.run([sys.executable, GATEWAY, "invite", "--db", self.db, *args], capture_output=True, text=True, check=True)
        return out.stdout.split()

    def applied(self, party, op_id):
        def done():
            return self.ok("GET", "/api/v1/operation/" + op_id, token=party.token)["state"] != "queued"
        self.wait_until(done, timeout=30)
        return self.ok("GET", "/api/v1/operation/" + op_id, token=party.token)

    def balances(self, party):
        return {b["currency"]: b["amount"] for b in self.ok("GET", "/api/v1/account", token=party.token)["balances"]}

    def run_test(self):
        node = self.nodes[0]
        self.db = os.path.join(self.options.tmpdir, "gateway.sqlite")
        static = os.path.join(self.options.tmpdir, "static")
        os.mkdir(static)
        with open(os.path.join(static, "index.html"), "w", encoding="utf8") as f:
            f.write("<p>wallet</p>")
        with open(os.path.join(self.options.tmpdir, "outside.txt"), "w", encoding="utf8") as f:
            f.write("not served")
        self.port = free_port()
        codes = self.invite("create", "-n", "5", "--note", "test")
        assert_equal(len(codes), 5)
        gateway = subprocess.Popen([sys.executable, GATEWAY, "serve", "--db", self.db, "--rpc-url", node.url, "--port", str(self.port),
                                    "--static", static, "--batch-seconds", "0.5", "--submits-per-minute", str(SUBMITS_PER_MINUTE),
                                    "--deposit-limit-per-day", str(DEPOSIT_LIMIT)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            self.wait_until(lambda: self.is_up(), timeout=30)
            self.run_checks(node, codes)
        finally:
            gateway.terminate()
            output = gateway.communicate(timeout=20)[0]
            self.log.info("gateway output: %s", output.strip()[-600:])
        assert "fault:" not in output, output

    def is_up(self):
        try:
            return self.http("GET", "/api/v1/health")[0] == 200
        except OSError:
            return False

    def run_checks(self, node, codes):
        wallet, merchant, thief, late = Party(1), Party(2), Party(3), Party(4)
        instance = bytes.fromhex(node.l2getstate()["instance"])

        self.log.info("Without a token nothing answers but the health address and the served folder")
        for path in ("/api/v1/info", "/api/v1/account", "/api/v1/history", "/api/v1/operation/" + "00" * 32, "/api/v1/request/" + "00" * 32):
            self.refused(401, "no_token", "GET", path)
        self.refused(401, "no_token", "POST", "/api/v1/submit", {"operation": "00"})
        self.refused(401, "no_token", "POST", "/api/v1/request", {"currency": USD, "amount": 1})
        self.refused(401, "no_token", "GET", "/api/v1/info", token="ab" * 32)
        self.refused(401, "no_token", "GET", "/api/v1/info", token="not a token")
        assert_equal(self.http("GET", "/"), (200, b"<p>wallet</p>"))
        assert_equal(self.http("GET", "/index.html"), (200, b"<p>wallet</p>"))
        for path in ("/../outside.txt", "/%2e%2e/outside.txt", "/..%2foutside.txt", "/static/../../outside.txt", "/nothing.js"):
            self.refused(404, "not_found", "GET", path)
        self.refused(404, "not_found", "GET", "/api/v2/info")

        self.log.info("An invitation: one code, one account, once")
        self.refused(403, "bad_code", "POST", "/api/v1/invite/redeem", {"code": "AAAAA-AAAAA", "account": wallet.hex})
        self.refused(400, "bad_request", "POST", "/api/v1/invite/redeem", {"code": codes[0], "account": "xyz"})
        self.refused(400, "bad_request", "POST", "/api/v1/invite/redeem", {"code": codes[0], "account": wallet.hex.upper()})
        self.refused(400, "bad_json", "POST", "/api/v1/invite/redeem", raw=b"{not json")
        self.refused(400, "bad_json", "POST", "/api/v1/invite/redeem", raw=b"[1]")
        self.refused(413, "too_large", "POST", "/api/v1/invite/redeem", raw=b"{" + b" " * 5000 + b"}")
        answer = self.ok("POST", "/api/v1/invite/redeem", {"code": codes[0].lower(), "account": wallet.hex})
        wallet.token = answer["token"]
        assert_equal((len(wallet.token), answer["account"]), (64, wallet.hex))
        self.refused(403, "bad_code", "POST", "/api/v1/invite/redeem", {"code": codes[0], "account": thief.hex})  # used
        merchant.token = self.ok("POST", "/api/v1/invite/redeem", {"code": codes[1], "account": merchant.hex})["token"]
        thief.token = self.ok("POST", "/api/v1/invite/redeem", {"code": codes[2], "account": thief.hex})["token"]
        listing = " ".join(self.invite("list"))
        assert "used by " + wallet.hex[:16] in listing and "not used" in listing, listing
        assert codes[0] not in listing and codes[3] not in listing, "a full code is printed once, when it is made"

        info = self.ok("GET", "/api/v1/info", token=wallet.token)
        assert_equal((info["instance"], info["account"], info["deposit_limit_per_day"], info["conversion_open"], info["batch_count"]),
                     (instance.hex(), wallet.hex, DEPOSIT_LIMIT, False, 0))
        assert_equal(self.ok("GET", "/api/v1/account", token=wallet.token), {"account": wallet.hex, "nonce": 0, "converter": False, "balances": []})

        self.log.info("Test credits: within the limit, and the gateway asks for the batch itself")
        self.refused(403, "deposit_limit", "POST", "/api/v1/submit",
                     {"operation": wallet.op(instance, DEPOSIT, currency=USD, amount=DEPOSIT_LIMIT + 1)}, wallet.token)
        self.refused(403, "deposit_limit", "POST", "/api/v1/submit", {"operation": wallet.op(instance, DEPOSIT, currency=USD, amount=0)}, wallet.token)
        self.refused(403, "deposit_limit", "POST", "/api/v1/submit", {"operation": wallet.op(instance, DEPOSIT, currency=USD, amount=-5)}, wallet.token)
        deposit = wallet.op(instance, DEPOSIT, currency=USD, amount=50000)
        answer = self.ok("POST", "/api/v1/submit", {"operation": deposit}, wallet.token)
        assert_equal((answer["operation_id"], answer["state"]), (hashlib.sha256(bytes.fromhex(deposit)).hexdigest(), "queued"))
        assert_equal(self.applied(wallet, answer["operation_id"])["status"], "ok")  # nobody called l2makebatch
        wallet.nonce = 1
        assert_equal(self.balances(wallet), {USD: 50000})
        assert_equal(node.l2getstate()["batch_count"], 1)
        # The same bytes again: the gateway counts them against the limit before the node sees them.
        self.refused(403, "deposit_limit", "POST", "/api/v1/submit", {"operation": deposit}, wallet.token)
        # 50,000 of 70,000 are used today: 20,001 more is refused, 20,000 passes, then nothing is left.
        self.refused(403, "deposit_limit", "POST", "/api/v1/submit", {"operation": wallet.op(instance, DEPOSIT, currency=EUR, amount=20001)}, wallet.token)
        second = self.ok("POST", "/api/v1/submit", {"operation": wallet.op(instance, DEPOSIT, currency=EUR, amount=20000)}, wallet.token)
        assert_equal(self.applied(wallet, second["operation_id"])["status"], "ok")
        wallet.nonce = 2
        self.refused(403, "deposit_limit", "POST", "/api/v1/submit", {"operation": wallet.op(instance, DEPOSIT, currency=USD, amount=1)}, wallet.token)
        assert_equal(self.balances(wallet), {USD: 50000, EUR: 20000})
        # Another account has its own limit.
        self.ok("POST", "/api/v1/submit", {"operation": thief.op(instance, DEPOSIT, currency=USD, amount=100)}, thief.token)
        thief.nonce = 1

        self.log.info("A token submits for its own account only, and what the node refuses comes back as a refusal")
        self.refused(403, "not_your_account", "POST", "/api/v1/submit",
                     {"operation": wallet.op(instance, PAY, currency=USD, amount=10, to=thief.account)}, thief.token)
        forged = bytearray(bytes.fromhex(thief.op(instance, PAY, currency=USD, amount=10, to=thief.account)))
        forged[1:33] = wallet.account  # the thief signs, the body names the wallet
        self.refused(400, "refused_by_node", "POST", "/api/v1/submit", {"operation": forged.hex()}, wallet.token)
        for bad in ("", "zz", "00", "01" * 162, "09" + "00" * 300, "01" * 401, 5, None):
            self.refused(400, "bad_operation", "POST", "/api/v1/submit", {"operation": bad}, wallet.token)
        other_instance = wallet.op(bytes(32), PAY, currency=USD, amount=10, to=merchant.account)
        self.refused(400, "refused_by_node", "POST", "/api/v1/submit", {"operation": other_instance}, wallet.token)
        self.refused(403, "conversion_closed", "POST", "/api/v1/submit",
                     {"operation": wallet.op(instance, PAY_CONVERT, currency=USD, amount=10, to=merchant.account, converter=thief.account,
                                             recv_currency=EUR, recv_amount=9)}, wallet.token)
        self.refused(403, "conversion_closed", "POST", "/api/v1/submit", {"operation": thief.op(instance, SET_CONVERTER, flag=1)}, thief.token)
        assert_equal(self.balances(wallet), {USD: 50000, EUR: 20000})

        self.log.info("The merchant asks for 12.50 O; the wallet reads the request and pays it")
        self.refused(400, "bad_request", "POST", "/api/v1/request", {"currency": USD, "amount": "1250"}, merchant.token)
        self.refused(400, "bad_request", "POST", "/api/v1/request", {"currency": USD, "amount": 12.5}, merchant.token)
        self.refused(400, "bad_request", "POST", "/api/v1/request", {"currency": True, "amount": 1}, merchant.token)
        self.refused(400, "refused_by_node", "POST", "/api/v1/request", {"currency": USD, "amount": 0}, merchant.token)
        request = self.ok("POST", "/api/v1/request", {"currency": USD, "amount": 1250, "reference": "order 1"}, merchant.token)
        assert_equal((request["payee"], request["currency"], request["amount"], request["reference"], request["paid"]),
                     (merchant.hex, USD, 1250, "order 1", False))
        rid = request["request_id"]
        seen = self.ok("GET", "/api/v1/request/" + rid, token=wallet.token)
        assert_equal((seen["payee"], seen["amount"], seen["paid"]), (merchant.hex, 1250, False))
        self.refused(404, "not_found", "GET", "/api/v1/request/" + "ab" * 32, token=wallet.token)
        self.refused(400, "bad_request", "GET", "/api/v1/request/xyz", token=wallet.token)
        pay_hex = wallet.op(instance, PAY, currency=USD, amount=1250, to=merchant.account, reference=bytes.fromhex(rid))
        pay = self.ok("POST", "/api/v1/submit", {"operation": pay_hex}, wallet.token)
        self.refused(409, "already_known", "POST", "/api/v1/submit", {"operation": pay_hex}, wallet.token)  # while it waits
        assert_equal(self.applied(wallet, pay["operation_id"])["status"], "ok")
        self.refused(409, "already_known", "POST", "/api/v1/submit", {"operation": pay_hex}, wallet.token)  # and once applied
        wallet.nonce = 3
        paid = self.ok("GET", "/api/v1/request/" + rid, token=merchant.token)
        assert_equal((paid["paid"], paid["payer"], paid["received"], paid["operation_id"]), (True, wallet.hex, 1250, pay["operation_id"]))
        assert_equal(self.balances(wallet), {USD: 48750, EUR: 20000})
        assert_equal(self.balances(merchant), {USD: 1250})

        self.log.info("A payment that fails moves nothing and does not reach the merchant's history")
        broke = self.ok("POST", "/api/v1/submit", {"operation": thief.op(instance, PAY, currency=USD, amount=101, to=merchant.account)}, thief.token)
        failed = self.applied(thief, broke["operation_id"])
        assert_equal(failed["state"], "failed")
        assert failed["status"] != "ok"
        assert_equal(self.balances(merchant), {USD: 1250})

        self.log.info("History: each account sees its own side")
        mine = self.ok("GET", "/api/v1/history", token=wallet.token)["operations"]
        assert_equal(sorted((o["kind"], o["direction"], o["amount"], o["state"]) for o in mine),
                     [("deposit", "out", 20000, "applied"), ("deposit", "out", 50000, "applied"), ("pay", "out", 1250, "applied")])
        theirs = self.ok("GET", "/api/v1/history", token=merchant.token)["operations"]
        assert_equal([(o["kind"], o["direction"], o["amount"], o["from"], o["reference"], o["state"]) for o in theirs],
                     [("pay", "in", 1250, wallet.hex, rid, "applied")])
        thiefs = self.ok("GET", "/api/v1/history", token=thief.token)["operations"]
        assert_equal(sorted((o["kind"], o["state"]) for o in thiefs), [("deposit", "applied"), ("pay", "failed")])

        self.log.info("Too many operations in a minute are refused; a withdrawn invitation stops its token")
        # A fresh account: every attempt counts, the refused ones too. The limit is per account.
        hasty = Party(6)
        hasty.token = self.ok("POST", "/api/v1/invite/redeem", {"code": codes[4], "account": hasty.hex})["token"]
        statuses = [self.http("POST", "/api/v1/submit", {"operation": "00"}, hasty.token)[0] for _ in range(SUBMITS_PER_MINUTE + 3)]
        assert_equal(statuses, [400] * SUBMITS_PER_MINUTE + [429] * 3)
        assert_equal(self.http("GET", "/api/v1/account", token=hasty.token)[0], 200)  # reading is counted apart
        self.refused(400, "bad_operation", "POST", "/api/v1/submit", {"operation": "00"}, merchant.token)  # others are not slowed
        assert_equal(self.invite("revoke", codes[2][:5])[0], "1")
        self.refused(401, "no_token", "GET", "/api/v1/account", token=thief.token)
        assert_equal(self.invite("revoke", codes[3][:5])[0], "1")
        self.refused(403, "bad_code", "POST", "/api/v1/invite/redeem", {"code": codes[3], "account": late.hex})

        self.log.info("Guessing invitation codes is slowed: ten attempts per address in ten minutes")
        # Nine attempts were made above (the two refused as bad JSON and the one too large never reached the count).
        self.refused(403, "bad_code", "POST", "/api/v1/invite/redeem", {"code": "BBBBB-BBBBB", "account": late.hex})
        self.refused(429, "too_many_attempts", "POST", "/api/v1/invite/redeem", {"code": "CCCCC-CCCCC", "account": late.hex})
        self.refused(429, "too_many_attempts", "POST", "/api/v1/invite/redeem", {"code": codes[0], "account": late.hex})
        assert_equal(self.http("GET", "/api/v1/account", token=wallet.token)[0], 200)  # a token already given still works

        self.log.info("The node's own state is what the gateway said")
        assert_equal({b["currency"]: b["amount"] for b in node.l2getaccount(merchant.hex)["balances"]}, {USD: 1250})
        assert_equal(node.l2getstate()["queued"], 0)


if __name__ == "__main__":
    OTestnetGateway(__file__).main()
