# O test network: the gateway

`gateway.py` is the only door between testers and a node that runs the Layer 2
**prototype** (`-olayer2prototype`). The prototype moves **test credits without
value**; the node refuses to start it on mainnet.

A node's command interface must never face the internet. The gateway runs on
the same machine as the node, listens on 127.0.0.1, and lets through a short
list of things. It holds no key and signs nothing: a wallet signs its
operations, the node checks every signature.

## What it enforces

| Rule | Default |
|---|---|
| Invitation only: a one-time code gives one account a token; no token, no answer | |
| A token reads its own account and submits operations of its own account only | |
| Test credits (`DEPOSIT`) per account and per UTC day | 70,000 units (700 O) |
| Conversions (`PAY_CONVERT`, `SET_CONVERTER`) | closed |
| Operations per account per minute | 30 |
| Requests per account per minute | 300 |
| Invitation attempts per address per ten minutes | 10 |
| The node is asked for a batch when operations wait | every 5 seconds |

The limit on test credits is a setting of this test network, not a rule of O.
Conversions stay closed because the gateway sets no rate table: rates and who
converts are not decided.

## Run it next to a local node

```
bitcoind -regtest -olayer2prototype=1 -daemon
contrib/o-testnet/gateway.py invite --db gateway.sqlite create -n 3 --note "first testers"
contrib/o-testnet/gateway.py serve  --db gateway.sqlite \
    --rpc-url http://127.0.0.1:18443 --rpc-cookie-file ~/.bitcoin/regtest/.cookie --static ./wallet
```

Python 3.10 or later, standard library only. A code is printed once, when it is
made; the database keeps its hash and its first five characters.
`invite list` shows which codes are used, `invite revoke ABCDE` withdraws one
and stops its token.

## Addresses

All under `/api/v1`. Every address but the first two needs `Authorization: Bearer <token>`.

| Method | Address | What |
|---|---|---|
| GET | `/health` | the gateway is up |
| POST | `/invite/redeem` | `{code, account}` gives `{token}` |
| GET | `/info` | the instance id a wallet signs for, the limits |
| GET | `/account` | nonce and balances of the token's account |
| POST | `/submit` | `{operation}`: a signed operation in hex |
| GET | `/operation/<id>` | queued, applied or failed |
| POST | `/request` | a merchant asks for `{currency, amount, reference}` |
| GET | `/request/<id>` | the request, and whether it is paid |
| GET | `/history` | the last 50 operations of the token's account, both directions |

A refusal is `{"error": "<name>", "message": "<text>"}` with an HTTP status of 4xx or 503.

## Not here

- TLS: put a reverse proxy in front and start the gateway with `--trust-proxy`.
- Any link to Layer 1, any real coin, fees, rewards.
- More than one node: this gateway talks to the batch maker of one instance.

Test: `test/functional/feature_o_testnet_gateway.py`.
