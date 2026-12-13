# O Blockchain Documentation

## In this repository

| File | What |
|---|---|
| [README.md](README.md) | What the project is, what works today, what does not, quick start |
| [INSTALL.md](INSTALL.md) | Build instructions |
| [CONTRIBUTING.md](CONTRIBUTING.md) | How to contribute |
| [SECURITY.md](SECURITY.md) | How to report a vulnerability |
| [doc/SPEC_CONFORMANCE_AUDIT_2026-08.md](doc/SPEC_CONFORMANCE_AUDIT_2026-08.md) | Audit of the code against the published design, August 2026 |
| [contrib/o-testenv/README.md](contrib/o-testenv/README.md) | The test environment: build without root, walk the O flows, verify users on a test network |
| `doc/` | Bitcoin Core's own technical documentation, inherited |

Every O command documents itself: `bitcoin-cli help` lists the commands,
`bitcoin-cli help <command>` gives the arguments and the result.

## On the wiki

https://github.com/cno127/o-blockchain/wiki

### Start here
- [Home](https://github.com/cno127/o-blockchain/wiki/Home) — what the project is and where the code stands
- [Open Problems](https://github.com/cno127/o-blockchain/wiki/Open-Problems) — the list of what is broken or missing, with code pointers
- [Contributing](https://github.com/cno127/o-blockchain/wiki/Contributing)
- [Installation](https://github.com/cno127/o-blockchain/wiki/Installation)
- [Testing Guide](https://github.com/cno127/o-blockchain/wiki/Testing-Guide)
- [RPC Commands](https://github.com/cno127/o-blockchain/wiki/RPC-Commands) — generated from the node's own help

### What the code holds today
- [Stabilization: what is coded](https://github.com/cno127/o-blockchain/wiki/Stabilization-Implementation)
- [Layer 2 Prototype](https://github.com/cno127/o-blockchain/wiki/Layer-2-Prototype)
- [Basic Income: what is coded](https://github.com/cno127/o-blockchain/wiki/Basic-Income-Implementation)
- [Planetary Restoration: what is coded](https://github.com/cno127/o-blockchain/wiki/Planetary-Restoration-Implementation)

### The design
- [Architecture Overview](https://github.com/cno127/o-blockchain/wiki/Architecture-Overview)
- [Stabilization System](https://github.com/cno127/o-blockchain/wiki/Stabilization-System)
- [Measurement System Overview](https://github.com/cno127/o-blockchain/wiki/Measurement-System-Overview)
- [Invitation System](https://github.com/cno127/o-blockchain/wiki/Invitation-System)
- [Transaction Types](https://github.com/cno127/o-blockchain/wiki/Transaction-Types)
- [Currency Coverage](https://github.com/cno127/o-blockchain/wiki/Currency-Coverage)
- [Scalability Overview](https://github.com/cno127/o-blockchain/wiki/Scalability-Overview)

The design pages were written in 2025. Each one says at its top how it stands
against the code; where a design page and [Open Problems](https://github.com/cno127/o-blockchain/wiki/Open-Problems)
disagree, Open Problems is right.

### The goals
- [Universal Basic Income](https://github.com/cno127/o-blockchain/wiki/Universal-Basic-Income)
- [Immigration Impact](https://github.com/cno127/o-blockchain/wiki/Immigration-Impact)
- [Climate Change Solution](https://github.com/cno127/o-blockchain/wiki/Climate-Change-Solution)

The reasoning behind the design is in the
[O article series](https://o.international/articles/).

## Improving the documentation

A page that claims something the code does not do is a bug: fixing it is a
welcome contribution. The wiki is a git repository:

```bash
git clone https://github.com/cno127/o-blockchain.wiki.git
```

## Contact

- Website: [o.international](https://o.international)
- Email: support@o.international
- Questions and bugs: [GitHub issues](https://github.com/cno127/o-blockchain/issues)
