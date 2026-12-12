#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Gateway of the O test network: the only door between testers and a node that
runs the Layer 2 PROTOTYPE (-olayer2prototype, test credits without value).

A node's command interface must never face the internet. This program stands in
front of it, on the same machine, and lets through a short list of things:

  - invitation only: a one-time code gives one account a token; no token, no answer
  - a token reads its own account and submits operations signed by its own account
  - the gateway never holds a key and never signs; the node checks every signature
  - test credits (DEPOSIT) are limited per account and per day
  - conversions are closed unless switched on (no rate table is set by this program)
  - it asks the node for a batch every few seconds when operations wait

Python standard library only. It listens on 127.0.0.1: put a TLS reverse proxy
in front of it. See README.md in this folder.

  gateway.py serve  --db FILE --rpc-url http://USER:PASS@127.0.0.1:PORT [--static DIR]
  gateway.py invite --db FILE create [-n COUNT] [--note TEXT]
  gateway.py invite --db FILE list
  gateway.py invite --db FILE revoke PREFIX
"""
import argparse
import base64
import collections
import hashlib
import http.client
import json
import mimetypes
import os
import secrets
import sqlite3
import struct
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DEPOSIT, WITHDRAW, PAY, PAY_CONVERT, SET_CONVERTER = 1, 2, 3, 4, 5
KIND_NAMES = {DEPOSIT: "deposit", WITHDRAW: "withdraw", PAY: "pay", PAY_CONVERT: "pay_convert", SET_CONVERTER: "set_converter"}
BODY_SIZE = 162            # bytes of an operation before its key and signature (format 3)
MAX_OPERATION_SIZE = 400   # body + algorithm byte + key + signature, with room to spare
MAX_REQUEST_BYTES = 4096
CODE_ALPHABET = "ABCDEFGHJKMNPQRSTUVWXYZ23456789"  # no 0 O 1 I L
ZERO32 = bytes(32)


def sha256_hex(data):
    return hashlib.sha256(data).hexdigest()


def is_hex(text, size):
    if not isinstance(text, str) or len(text) != 2 * size:
        return False
    try:
        bytes.fromhex(text)
    except ValueError:
        return False
    return text == text.lower()


def parse_operation(raw):
    """The fields of an operation's body. The node is the judge of the signature; this reads what is asked."""
    if len(raw) <= BODY_SIZE or len(raw) > MAX_OPERATION_SIZE:
        return None
    kind = raw[0]
    if kind not in KIND_NAMES:
        return None
    currency, amount, recv_currency, recv_amount, nonce, flag = struct.unpack("<IqIqQB", raw[97:130])
    return {"kind": kind, "from": raw[1:33].hex(), "to": raw[33:65].hex(), "converter": raw[65:97].hex(),
            "currency": currency, "amount": amount, "recv_currency": recv_currency, "recv_amount": recv_amount,
            "nonce": nonce, "flag": flag, "reference": raw[130:162].hex()}


class NodeError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code
        self.message = message


class Node:
    """JSON-RPC to the node on this machine."""

    def __init__(self, url, cookie_file=None, timeout=20):
        parts = urllib.parse.urlsplit(url)
        self.host, self.port, self.timeout = parts.hostname, parts.port, timeout
        self.user, self.password, self.cookie_file = parts.username, parts.password, cookie_file
        if not self.cookie_file and self.user is None:
            raise SystemExit("give the node's user and password in --rpc-url, or --rpc-cookie-file")

    def _auth(self):
        if self.cookie_file:
            with open(self.cookie_file, encoding="utf8") as f:
                pair = f.read().strip()
        else:
            pair = f"{urllib.parse.unquote(self.user)}:{urllib.parse.unquote(self.password or '')}"
        return "Basic " + base64.b64encode(pair.encode()).decode()

    def call(self, method, *params):
        conn = http.client.HTTPConnection(self.host, self.port, timeout=self.timeout)
        try:
            conn.request("POST", "/", json.dumps({"jsonrpc": "1.0", "id": "gw", "method": method, "params": list(params)}),
                         {"Authorization": self._auth(), "Content-Type": "application/json"})
            resp = conn.getresponse()
            text = resp.read().decode("utf8", "replace")
        except OSError as e:
            raise NodeError(None, "the node does not answer") from e
        finally:
            conn.close()
        try:
            reply = json.loads(text)
        except ValueError as e:
            raise NodeError(None, f"the node answered HTTP {resp.status}") from e
        if reply.get("error"):
            raise NodeError(reply["error"].get("code"), reply["error"].get("message", ""))
        return reply["result"]


class Store:
    """Invitations, tokens and the operations that went through. One file, one lock."""

    def __init__(self, path):
        self.lock = threading.Lock()
        self.db = sqlite3.connect(path, check_same_thread=False, isolation_level=None)
        self.db.executescript("""
            PRAGMA journal_mode=WAL;
            CREATE TABLE IF NOT EXISTS invite (code_hash TEXT PRIMARY KEY, prefix TEXT, note TEXT, created INTEGER,
                                               redeemed INTEGER, account TEXT, revoked INTEGER DEFAULT 0);
            CREATE TABLE IF NOT EXISTS token (token_hash TEXT PRIMARY KEY, account TEXT, created INTEGER, code_hash TEXT);
            CREATE TABLE IF NOT EXISTS op (id TEXT PRIMARY KEY, kind INTEGER, sender TEXT, receiver TEXT, currency INTEGER,
                                           amount INTEGER, recv_currency INTEGER, recv_amount INTEGER, reference TEXT,
                                           submitted INTEGER, state TEXT, status TEXT, batch INTEGER);
            CREATE INDEX IF NOT EXISTS op_sender ON op (sender, submitted);
            CREATE INDEX IF NOT EXISTS op_receiver ON op (receiver, submitted);
        """)

    def run(self, sql, *args):
        with self.lock:
            return self.db.execute(sql, args).fetchall()

    # invitations
    def create_invite(self, note):
        code = "-".join("".join(secrets.choice(CODE_ALPHABET) for _ in range(5)) for _ in range(2))
        self.run("INSERT INTO invite (code_hash, prefix, note, created) VALUES (?,?,?,?)",
                 sha256_hex(code.encode()), code[:5], note, int(time.time()))
        return code

    def redeem(self, code, account):
        """One code, one account, once. Returns a new token, or None."""
        code_hash = sha256_hex(code.strip().upper().encode())
        token = secrets.token_hex(32)
        with self.lock:
            cur = self.db.execute("UPDATE invite SET redeemed=?, account=? WHERE code_hash=? AND redeemed IS NULL AND revoked=0",
                                  (int(time.time()), account, code_hash))
            if cur.rowcount != 1:
                return None
            self.db.execute("INSERT INTO token (token_hash, account, created, code_hash) VALUES (?,?,?,?)",
                            (sha256_hex(token.encode()), account, int(time.time()), code_hash))
        return token

    def account_of(self, token):
        rows = self.run("SELECT t.account FROM token t JOIN invite i ON i.code_hash=t.code_hash WHERE t.token_hash=? AND i.revoked=0",
                        sha256_hex(token.encode()))
        return rows[0][0] if rows else None

    # operations
    def deposits_since(self, account, since):
        return self.run("SELECT COALESCE(SUM(amount),0) FROM op WHERE sender=? AND kind=? AND submitted>=?", account, DEPOSIT, since)[0][0]

    def record(self, op_id, op, now):
        receiver = op["to"] if op["kind"] in (PAY, PAY_CONVERT) else ""
        self.run("INSERT OR IGNORE INTO op VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)", op_id, op["kind"], op["from"], receiver, op["currency"],
                 op["amount"], op["recv_currency"], op["recv_amount"], op["reference"], now, "queued", "", 0)

    def history(self, account, limit):
        return self.run("SELECT id, kind, sender, receiver, currency, amount, recv_currency, recv_amount, reference, submitted, state, status, batch"
                        " FROM op WHERE sender=? OR receiver=? ORDER BY submitted DESC, id LIMIT ?", account, account, limit)

    def settle(self, op_id, state, status, batch):
        self.run("UPDATE op SET state=?, status=?, batch=? WHERE id=?", state, status, batch, op_id)


class Window:
    """At most `limit` events per `seconds`, per key. In memory: a restart forgets it."""

    def __init__(self, limit, seconds):
        self.limit, self.seconds, self.lock, self.events = limit, seconds, threading.Lock(), collections.defaultdict(collections.deque)

    def allow(self, key, now=None):
        now = time.monotonic() if now is None else now
        with self.lock:
            q = self.events[key]
            while q and q[0] <= now - self.seconds:
                q.popleft()
            if len(q) >= self.limit:
                return False
            q.append(now)
            return True


class Refused(Exception):
    def __init__(self, status, error, message):
        super().__init__(message)
        self.status, self.error, self.message = status, error, message


class Gateway:
    def __init__(self, node, store, args):
        self.node, self.store, self.args = node, store, args
        self.requests = Window(args.requests_per_minute, 60)
        self.submits = Window(args.submits_per_minute, 60)
        self.redeems = Window(args.redeems_per_10_minutes, 600)
        self.stop = threading.Event()
        self.deposit_lock = threading.Lock()  # the limit is read and spent under one lock

    # ---- the batch maker's clock
    def batch_loop(self):
        while not self.stop.wait(self.args.batch_seconds):
            try:
                if self.node.call("l2getstate")["queued"] > 0:
                    self.node.call("l2makebatch")
            except NodeError as e:
                print(f"batch: {e.message}", file=sys.stderr, flush=True)

    # ---- what a request may do
    def node_call(self, method, *params):
        try:
            return self.node.call(method, *params)
        except NodeError as e:
            if e.code is None or "prototype is off" in e.message or "queue is full" in e.message:
                raise Refused(503, "node_unavailable", e.message) from e
            if e.code == -27:
                raise Refused(409, "already_known", e.message) from e
            if e.message.startswith("No payment request"):
                raise Refused(404, "not_found", e.message) from e
            raise Refused(400, "refused_by_node", e.message) from e

    def redeem(self, body, client):
        if not self.redeems.allow(client):
            raise Refused(429, "too_many_attempts", "too many invitation attempts from this address, wait ten minutes")
        code, account = body.get("code"), body.get("account")
        if not isinstance(code, str) or not 1 <= len(code) <= 32 or not is_hex(account, 32):
            raise Refused(400, "bad_request", "give a code and an account (64 lowercase hex characters)")
        token = self.store.redeem(code, account)
        if token is None:
            raise Refused(403, "bad_code", "this invitation code is unknown, already used or withdrawn")
        return {"token": token, "account": account}

    def info(self, account):
        state = self.node_call("l2getstate")
        return {"network": "O test network: Layer 2 prototype, test credits without value",
                "instance": state["instance"], "batch_count": state["batch_count"], "queued": state["queued"],
                "batch_seconds": self.args.batch_seconds, "deposit_limit_per_day": self.args.deposit_limit_per_day,
                "conversion_open": self.args.allow_convert, "account": account}

    def submit(self, body, account):
        if not self.submits.allow(account):
            raise Refused(429, "too_many_operations", "too many operations in one minute")
        text = body.get("operation")
        try:
            raw = bytes.fromhex(text) if isinstance(text, str) else None
        except ValueError:
            raw = None
        op = parse_operation(raw) if raw else None
        if op is None:
            raise Refused(400, "bad_operation", "not the byte form of an operation")
        if op["from"] != account:
            raise Refused(403, "not_your_account", "this token submits operations of its own account only")
        if op["kind"] in (PAY_CONVERT, SET_CONVERTER) and not self.args.allow_convert:
            raise Refused(403, "conversion_closed", "conversions are not open on this test network")
        now = int(time.time())
        if op["kind"] != DEPOSIT:
            return self.pass_on(text, op, now)
        with self.deposit_lock:
            used = self.store.deposits_since(account, now - now % 86400)
            if op["amount"] <= 0 or used + op["amount"] > self.args.deposit_limit_per_day:
                raise Refused(403, "deposit_limit", f"test credits are limited to {self.args.deposit_limit_per_day} units per account"
                                                    f" and per day (UTC); {max(self.args.deposit_limit_per_day - used, 0)} left today")
            return self.pass_on(text, op, now)

    def pass_on(self, text, op, now):
        answer = self.node_call("l2submit", text)
        self.store.record(answer["operation_id"], op, now)
        return {"operation_id": answer["operation_id"], "state": answer["state"]}

    def operation(self, op_id):
        if not is_hex(op_id, 32):
            raise Refused(400, "bad_request", "an operation id is 64 lowercase hex characters")
        answer = self.node_call("l2getoperation", op_id)
        if answer["state"] in ("applied", "failed"):
            self.store.settle(op_id, answer["state"], answer["status"], answer["batch"])
        return answer

    def create_request(self, body, account):
        currency, amount, reference = body.get("currency"), body.get("amount"), body.get("reference", "")
        if type(currency) is not int or type(amount) is not int or not isinstance(reference, str):
            raise Refused(400, "bad_request", "give currency and amount as whole numbers, reference as text")
        return self.node_call("l2createpaymentrequest", account, currency, amount, reference)

    def payment_request(self, request_id):
        if not is_hex(request_id, 32):
            raise Refused(400, "bad_request", "a request id is 64 lowercase hex characters")
        return self.node_call("l2getpaymentrequest", request_id)

    def history(self, account):
        out = []
        for row in self.store.history(account, 50):
            op_id, kind, sender, receiver, currency, amount, recv_currency, recv_amount, reference, submitted, state, status, batch = row
            if state == "queued":
                try:
                    answer = self.node.call("l2getoperation", op_id)
                    if answer["state"] in ("applied", "failed"):
                        state, status, batch = answer["state"], answer["status"], answer["batch"]
                        self.store.settle(op_id, state, status, batch)
                except NodeError:
                    pass
            if receiver == account and sender != account and state != "applied":
                continue  # a payment that did not arrive is the payer's business
            out.append({"operation_id": op_id, "kind": KIND_NAMES[kind], "direction": "out" if sender == account else "in",
                        "from": sender, "to": receiver, "currency": currency, "amount": amount, "recv_currency": recv_currency,
                        "recv_amount": recv_amount, "reference": reference, "submitted": submitted, "state": state,
                        "status": status, "batch": batch})
        return {"account": account, "operations": out}


def make_handler(gw, static_dir):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        server_version = "o-testnet-gateway"
        sys_version = ""
        timeout = 15  # seconds a client may take to send its request

        def log_message(self, fmt, *a):  # one line per request, never a token or a code
            if gw.args.verbose:
                sys.stderr.write("%s %s\n" % (self.client(), fmt % a))

        def client(self):
            if gw.args.trust_proxy and self.headers.get("X-Forwarded-For"):
                return self.headers["X-Forwarded-For"].split(",")[-1].strip()
            return self.client_address[0]

        def send(self, status, payload, content_type="application/json"):
            data = payload if isinstance(payload, bytes) else json.dumps(payload).encode()
            self.send_response(status)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("Connection", "close")
            self.close_connection = True  # one request per connection: nothing left unread can be taken for a request
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(data)

        def account(self):
            header = self.headers.get("Authorization", "")
            token = header[7:].strip() if header.startswith("Bearer ") else ""
            account = gw.store.account_of(token) if is_hex(token, 32) else None
            if account is None:
                raise Refused(401, "no_token", "this test network is by invitation: redeem a code first")
            if not gw.requests.allow(account):
                raise Refused(429, "too_many_requests", "too many requests in one minute")
            return account

        def body(self):
            try:
                size = int(self.headers.get("Content-Length", "0"))
            except ValueError:
                size = -1
            if size < 0 or size > MAX_REQUEST_BYTES:
                self.close_connection = True
                raise Refused(413, "too_large", "request too large")
            try:
                data = json.loads(self.rfile.read(size) or b"{}")
            except ValueError as e:
                raise Refused(400, "bad_json", "the body is not JSON") from e
            if not isinstance(data, dict):
                raise Refused(400, "bad_json", "the body must be a JSON object")
            return data

        def route(self):
            path = urllib.parse.urlsplit(self.path).path
            parts = [p for p in path.split("/") if p]
            if parts[:2] != ["api", "v1"]:
                return self.static(path)
            rest, post = parts[2:], self.command == "POST"
            if rest == ["health"] and not post:
                return self.send(200, {"ok": True})
            if rest == ["invite", "redeem"] and post:
                return self.send(200, gw.redeem(self.body(), self.client()))
            account = self.account()
            if rest == ["info"] and not post:
                return self.send(200, gw.info(account))
            if rest == ["account"] and not post:
                return self.send(200, gw.node_call("l2getaccount", account))
            if rest == ["history"] and not post:
                return self.send(200, gw.history(account))
            if rest == ["submit"] and post:
                return self.send(200, gw.submit(self.body(), account))
            if len(rest) == 2 and rest[0] == "operation" and not post:
                return self.send(200, gw.operation(rest[1]))
            if rest == ["request"] and post:
                return self.send(200, gw.create_request(self.body(), account))
            if len(rest) == 2 and rest[0] == "request" and not post:
                return self.send(200, gw.payment_request(rest[1]))
            raise Refused(404, "not_found", "no such address")

        def static(self, path):
            if static_dir is None or self.command == "POST":
                raise Refused(404, "not_found", "no such address")
            root = os.path.realpath(static_dir)
            target = os.path.realpath(os.path.join(root, path.lstrip("/")))
            if os.path.isdir(target):
                target = os.path.join(target, "index.html")
            if os.path.commonpath([root, target]) != root or not os.path.isfile(target):
                raise Refused(404, "not_found", "no such address")
            with open(target, "rb") as f:
                self.send(200, f.read(), mimetypes.guess_type(target)[0] or "application/octet-stream")

        def handle_one(self):
            try:
                self.route()
            except Refused as e:
                self.send(e.status, {"error": e.error, "message": e.message})
            except Exception as e:  # noqa: BLE001  a fault here must not show its inside to a tester
                print(f"fault: {type(e).__name__}: {e}", file=sys.stderr, flush=True)
                self.send(500, {"error": "fault", "message": "the gateway failed on this request"})

        do_GET = do_POST = do_HEAD = handle_one

    return Handler


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    serve = sub.add_parser("serve")
    serve.add_argument("--db", required=True)
    serve.add_argument("--rpc-url", required=True, help="http://USER:PASS@127.0.0.1:PORT, or without user with --rpc-cookie-file")
    serve.add_argument("--rpc-cookie-file")
    serve.add_argument("--listen", default="127.0.0.1")
    serve.add_argument("--port", type=int, default=8480)
    serve.add_argument("--static", help="folder of files served at / (the wallet)")
    serve.add_argument("--batch-seconds", type=float, default=5.0, help="ask the node for a batch this often when operations wait")
    serve.add_argument("--deposit-limit-per-day", type=int, default=70000, help="test credits per account and per UTC day, in units (100 units = 1 O)")
    serve.add_argument("--allow-convert", action="store_true", help="let conversions through (needs a rate table set on the node by hand)")
    serve.add_argument("--requests-per-minute", type=int, default=300)
    serve.add_argument("--submits-per-minute", type=int, default=30)
    serve.add_argument("--redeems-per-10-minutes", type=int, default=10)
    serve.add_argument("--trust-proxy", action="store_true", help="read the client address from X-Forwarded-For (behind a reverse proxy only)")
    serve.add_argument("--verbose", action="store_true")
    invite = sub.add_parser("invite")
    invite.add_argument("--db", required=True)
    invite.add_argument("action", choices=["create", "list", "revoke"])
    invite.add_argument("prefix", nargs="?")
    invite.add_argument("-n", type=int, default=1)
    invite.add_argument("--note", default="")
    args = ap.parse_args()
    store = Store(args.db)

    if args.command == "invite":
        if args.action == "create":
            for _ in range(args.n):
                print(store.create_invite(args.note))
        elif args.action == "list":
            for prefix, note, created, redeemed, account, revoked in store.run(
                    "SELECT prefix, note, created, redeemed, account, revoked FROM invite ORDER BY created"):
                state = "withdrawn" if revoked else ("used by " + account[:16] if redeemed else "not used")
                print(f"{prefix}-*****  {time.strftime('%Y-%m-%d', time.gmtime(created))}  {state}  {note}")
        else:
            if not args.prefix:
                raise SystemExit("give the first five characters of the code")
            n = store.db.execute("UPDATE invite SET revoked=1 WHERE prefix=?", (args.prefix.upper(),)).rowcount
            print(f"{n} invitation(s) withdrawn; their tokens stop working")
        return

    gw = Gateway(Node(args.rpc_url, args.rpc_cookie_file), store, args)
    state = gw.node.call("l2getstate")
    if state.get("role") != "maker":
        raise SystemExit("the node is not the batch maker of its Layer 2 instance")
    threading.Thread(target=gw.batch_loop, daemon=True).start()
    server = ThreadingHTTPServer((args.listen, args.port), make_handler(gw, args.static))
    server.daemon_threads = True
    print(f"gateway on {args.listen}:{args.port}, instance {state['instance'][:16]}, batch {state['batch_count']}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        gw.stop.set()
        server.server_close()


if __name__ == "__main__":
    main()
