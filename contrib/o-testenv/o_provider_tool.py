#!/usr/bin/env python3
# Copyright (c) 2026 The O Blockchain Developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Identity provider of an O TEST network: make its key, sign a user's verification (issue #55).

  o_provider_tool.py newkey  --id testnet-operator --out provider.json
        writes the secret file and prints the option every node of the network is started with

  o_provider_tool.py option  --key provider.json
        prints that option again

  o_provider_tool.py approve --key provider.json --user-id alice --country FRA --currency OEUR \\
                             --pubkey <the user's 33-byte public key, hex> [--data '{"method":"video"}'] \\
                             [--timestamp <unix time>] [--expiration <unix time, 0 = one year>]
        prints the command the user runs in their own wallet

Test networks only: a main network node refuses the option. Needs the python package
`cryptography` 45 or later.
"""

import argparse
import json
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "test", "functional"))
from test_framework import o_identity_provider as idp  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    p = sub.add_parser("newkey")
    p.add_argument("--id", required=True, help="the name user verifications will carry (a-z, 0-9, _ and -, at most 50)")
    p.add_argument("--out", required=True, help="secret file to write (refused if it exists)")
    p = sub.add_parser("option")
    p.add_argument("--key", required=True)
    p = sub.add_parser("approve")
    p.add_argument("--key", required=True)
    p.add_argument("--user-id", required=True)
    p.add_argument("--country", required=True, help="ISO 3166-1 alpha-3, e.g. FRA")
    p.add_argument("--currency", required=True, help="birth currency, e.g. OEUR. It can never be changed afterwards.")
    p.add_argument("--pubkey", required=True, help="the user's public key (hex, 33 bytes), from their wallet")
    p.add_argument("--data", default='{"method":"test network operator"}')
    p.add_argument("--timestamp", type=int, default=0, help="default: now")
    p.add_argument("--expiration", type=int, default=0, help="0 = the node's default, one year after the timestamp")
    args = ap.parse_args()

    if not idp.available():
        sys.exit("the python package 'cryptography' (45 or later, with ML-DSA-44) is needed")

    if args.command == "newkey":
        provider = idp.TestProvider.generate(args.id)
        provider.save(args.out)
        print(f"secret written to {args.out} (keep it private)")
        print("start every node of the test network with:")
        print(provider.node_option())
        return
    provider = idp.TestProvider.load(args.key)
    if args.command == "option":
        print(provider.node_option())
        return
    timestamp = args.timestamp or int(time.time())
    signature = provider.approve(args.user_id, args.country, args.currency, args.data, timestamp, args.expiration, args.pubkey)
    print(json.dumps({
        "user_key": f"{provider.provider_id}:{args.user_id}",
        "timestamp": timestamp,
        "provider_signature": signature,
        "command": ["submituserverificationtx", args.user_id, provider.provider_id, args.country, args.currency, args.data,
                    signature, args.expiration, args.pubkey, str(timestamp)],
    }, indent=1))


if __name__ == "__main__":
    main()
