#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Helpers for the O logic-and-flow tests (feature_o_flow_*.py).

A flow test walks one user-visible flow step by step. Every step is a *check*
with a stable id. A check ends as:

    PASS     the step did what the flow needs
    FAIL     the step raised or returned something else
    BLOCKED  an earlier step it depends on did not pass, so it was not run

The test writes <name>.json into $O_FLOW_REPORT_DIR (when set) and fails only on
a FAIL whose id is not listed in o_flow_known_issues.json. A known issue that
passes is reported as "now passing" so the list can be trimmed.

These tests measure logic and flow. They make no claim about speed.
"""
import json
import os
import time
import traceback

KNOWN_ISSUES_FILE = os.path.join(os.path.dirname(os.path.realpath(__file__)), "o_flow_known_issues.json")


class Blocked(Exception):
    pass


class Flow:
    def __init__(self, test, name):
        self.test = test
        self.name = name
        self.checks = []          # ordered list of dicts
        self.status = {}          # id -> PASS / FAIL / BLOCKED
        self.values = {}          # id -> value returned by the step
        self.facts = {}           # free-form observations, not judged
        self.started = time.time()
        try:
            with open(KNOWN_ISSUES_FILE, encoding="utf-8") as f:
                self.known = json.load(f)
        except FileNotFoundError:
            self.known = {}

    def fact(self, key, value):
        """Record an observation that is reported but never judged."""
        self.facts[key] = value
        self.test.log.info(f"[fact] {key} = {short(value)}")

    def check(self, cid, title, fn, needs=()):
        """Run one step. Returns its value, or None when it did not pass."""
        assert cid not in self.status, f"duplicate check id {cid}"
        entry = dict(id=cid, title=title, needs=list(needs))
        missing = [n for n in needs if self.status.get(n) != "PASS"]
        if missing:
            entry.update(status="BLOCKED", detail="needs " + ", ".join(missing))
        else:
            try:
                value = fn()
                entry.update(status="PASS", detail=short(value))
                self.values[cid] = value
            except Exception as e:  # noqa: BLE001 - every failure is a result here
                entry.update(status="FAIL", detail=f"{type(e).__name__}: {short(str(e), 600)}",
                             where=traceback.format_exc(limit=3)[-600:])
        self.status[cid] = entry["status"]
        self.checks.append(entry)
        known = f" (known: {self.known[cid]})" if cid in self.known and entry["status"] != "PASS" else ""
        self.test.log.info(f"[{entry['status']:7}] {cid} {title}{known} :: {entry['detail']}")
        return self.values.get(cid)

    def finish(self):
        counts = {s: sum(1 for c in self.checks if c["status"] == s) for s in ("PASS", "FAIL", "BLOCKED")}
        new_fail = [c for c in self.checks if c["status"] == "FAIL" and c["id"] not in self.known]
        known_fail = [c for c in self.checks if c["status"] == "FAIL" and c["id"] in self.known]
        now_pass = [c for c in self.checks if c["status"] == "PASS" and c["id"] in self.known]
        report = dict(test=self.name, seconds=round(time.time() - self.started, 1), counts=counts,
                      new_failures=[c["id"] for c in new_fail], known_failures=[c["id"] for c in known_fail],
                      known_now_passing=[c["id"] for c in now_pass], checks=self.checks, facts=self.facts,
                      known_issues={c["id"]: self.known[c["id"]] for c in self.checks if c["id"] in self.known})
        out_dir = os.environ.get("O_FLOW_REPORT_DIR")
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
            with open(os.path.join(out_dir, self.name + ".json"), "w", encoding="utf-8") as f:
                json.dump(report, f, indent=1, default=str)
        log = self.test.log.info
        log("=" * 70)
        log(f"{self.name}: {counts['PASS']} pass, {counts['FAIL']} fail "
            f"({len(known_fail)} known, {len(new_fail)} new), {counts['BLOCKED']} blocked")
        for c in self.checks:
            if c["status"] != "PASS":
                log(f"  {c['status']:7} {c['id']} {c['title']} :: {c['detail']}")
        for c in now_pass:
            log(f"  NOW PASSING (remove from known issues): {c['id']}")
        log("=" * 70)
        if new_fail:
            raise AssertionError(f"{len(new_fail)} check(s) failed that are not known issues: "
                                 + ", ".join(c["id"] for c in new_fail))


def short(value, limit=240):
    text = value if isinstance(value, str) else json.dumps(value, default=str)
    return text if len(text) <= limit else text[:limit] + f"... ({len(text)} chars)"


def expect(condition, message):
    if not condition:
        raise AssertionError(message)


# The test framework starts nodes with -rpcdoccheck=1: a command whose result does not match its own
# documentation then answers "Internal bug detected ... returned incorrect type" instead of its result.
# The flow tests switch that off so that a flow can be followed to its end; the documentation
# mismatches are listed once, by feature_o_flow_rpc_surface.py (check RPC-07).
NO_DOC_CHECK = ["-rpcdoccheck=0"]


def differences(x, y, path=""):
    """Paths at which two JSON-like values differ, with both values."""
    if isinstance(x, dict) and isinstance(y, dict):
        out = []
        for k in sorted(set(x) | set(y)):
            out += differences(x.get(k, "<absent>"), y.get(k, "<absent>"), f"{path}.{k}" if path else str(k))
        return out
    return [] if x == y else [f"{path or 'value'}: {short(x, 120)} != {short(y, 120)}"]


def same_on_all(nodes, call):
    """call(node) must give the same value on every node. Returns that value."""
    values = [call(n) for n in nodes]
    for i, v in enumerate(values[1:], 1):
        if v != values[0]:
            diff = differences(values[0], v)
            raise AssertionError(f"node {i} differs from node 0 at {len(diff)} place(s): " + "; ".join(diff[:6]))
    return values[0]


def answer(call):
    """The result of a command, or its error text. Lets a test compare what nodes answer, error included."""
    try:
        return call()
    except Exception as e:  # noqa: BLE001
        return "ERROR: " + short(str(e), 160)


def same_answer_on_all(nodes, call):
    """Like same_on_all, but an error is an answer too: all nodes must give the same result or the same error."""
    return same_on_all(nodes, lambda n: answer(lambda: call(n)))


def o_state(node):
    """The O state a node reports through read-only commands that take no argument."""
    state = {}
    for cmd in ("getmeasurementstatistics", "getstabilizationstats", "getunstablecurrencies",
                "getstabilizationcoinstats", "getexchangeratestatistics", "getreadinessstatistics",
                "getpowpobstats", "getmeasurementrewardstats"):
        try:
            state[cmd] = getattr(node, cmd)()
        except Exception as e:  # noqa: BLE001
            state[cmd] = f"ERROR {short(str(e), 120)}"
    try:
        state["active_invites"] = len(node.getactiveinvites())
    except Exception as e:  # noqa: BLE001
        state["active_invites"] = f"ERROR {short(str(e), 120)}"
    return state


#: How the output of a reward transaction that carries an invitation starts:
#: OP_RETURN, "OBLK", version 1, message type 6.
INVITATION_OUTPUT_PREFIX = "6a044f424c4b01010106"


def _compact_size(n):
    return bytes([n]) if n < 253 else b"\xfd" + n.to_bytes(2, "little")


def parse_invitation_script(script_hex):
    """The fields of an output script that carries an invitation message, or None when it is not one.
    'id' is the identifier as the commands take it."""
    if not script_hex.startswith(INVITATION_OUTPUT_PREFIX):
        return None
    data = bytes.fromhex(script_hex[len(INVITATION_OUTPUT_PREFIX):])
    # One push: a length byte, OP_PUSHDATA1 (0x4c) and a length byte, or OP_PUSHDATA2 (0x4d) and two.
    data = data[2:] if data[0] == 0x4c else data[3:] if data[0] == 0x4d else data[1:]
    key_length = data[33]
    at = 34 + key_length
    kind = data[at]
    currency_length = data[at + 1]
    currency = data[at + 2:at + 2 + currency_length].decode()
    at += 2 + currency_length
    return {
        "id": data[:32][::-1].hex(),
        "key_algorithm": data[32],
        "user": data[34:34 + key_length].hex(),
        "kind": kind,
        "currency": currency,
        "created_at": int.from_bytes(data[at:at + 8], "little", signed=True),
        "expires_at": int.from_bytes(data[at + 8:at + 16], "little", signed=True),
        "block_height": int.from_bytes(data[at + 16:at + 20], "little", signed=True),
        # An invitation to validate (kinds 0x12, 0x15, 0x16) ends with the measurement it is for.
        "measurement": data[-32:][::-1].hex() if kind in (0x12, 0x15, 0x16) else None,
        "script": script_hex,
    }


def invitation_script_hex(invite_id, user, kind, currency, created_at, expires_at, block_height=0, key_algorithm=1, **_):
    """The output script that carries an invitation message, written field by field as the node writes it.
    No command builds one: the invitations of the chain are the ones a block draws."""
    user_bytes = bytes.fromhex(user)
    data = (bytes.fromhex(invite_id)[::-1]
            + bytes([key_algorithm]) + _compact_size(len(user_bytes)) + user_bytes
            + bytes([kind])
            + _compact_size(len(currency)) + currency.encode()
            + created_at.to_bytes(8, "little", signed=True)
            + expires_at.to_bytes(8, "little", signed=True)
            + block_height.to_bytes(4, "little", signed=True)
            + b"\x00")                                    # no signature
    push = bytes([len(data)]) if len(data) < 76 else b"\x4c" + bytes([len(data)])
    return INVITATION_OUTPUT_PREFIX + (push + data).hex()


def invitation_tx_hex(invite_id, user, kind, currency, created_at, expires_at):
    """An unfunded transaction whose one output carries an invitation message (to hand to sign_o_tx)."""
    script = bytes.fromhex(invitation_script_hex(invite_id, user, kind, currency, created_at, expires_at))
    return ("02000000" + "00" + "01" + "00" * 8 + _compact_size(len(script)).hex() + script.hex() + "00000000")


def block_invitation_list(node, height):
    """The invitations the block at this height carries in its reward transaction, in order: identifier
    ('id', as the commands take it), invited public key ('user'), kind (2 water price, 3 exchange rate),
    and the other fields of the message."""
    block = node.getblock(node.getblockhash(height), 2)
    found = []
    for out in block["tx"][0]["vout"]:
        fields = parse_invitation_script(out["scriptPubKey"]["hex"])
        if fields:
            found.append(fields)
    return found


def block_invitations(node, height):
    """How many invitations the block at this height carries in its reward transaction."""
    return len(block_invitation_list(node, height))


def sign_o_tx(wallet, tx_hex):
    """Fund and sign the unfunded transaction an O 'submit...tx' command returns. Returns signed hex."""
    funded = wallet.fundrawtransaction(tx_hex, {"changePosition": 1}, False)
    signed = wallet.signrawtransactionwithwallet(funded["hex"])
    expect(signed.get("complete"), f"wallet could not sign: {short(signed)}")
    return signed["hex"]


def send_o_tx(wallet, node, tx_hex):
    """Fund, sign and broadcast. The broadcast goes to the node's plain address: on this code base a
    node command sent to the wallet address answers "Node context not found" (check RPC-08)."""
    return node.sendrawtransaction(sign_o_tx(wallet, tx_hex))


def data_output_hex(node, signed_hex):
    for out in node.decoderawtransaction(signed_hex)["vout"]:
        if out["scriptPubKey"].get("type") in ("nulldata", "nonstandard") and out["scriptPubKey"]["hex"].startswith("6a"):
            return out["scriptPubKey"]["hex"]
    raise AssertionError("no data output in the transaction")


def op_return_hex(node, txid, blockhash=None):
    tx = node.getrawtransaction(txid, True, blockhash) if blockhash else node.getrawtransaction(txid, True)
    for out in tx["vout"]:
        if out["scriptPubKey"].get("type") == "nulldata":
            return out["scriptPubKey"]["hex"]
    raise AssertionError("no data output in the transaction")
