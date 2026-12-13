// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_AMOUNT_H
#define BITCOIN_CONSENSUS_AMOUNT_H

#include <cstdint>

/** Amount in satoshis (Can be negative) */
typedef int64_t CAmount;

/** The amount of satoshis in one BTC. */
static constexpr CAmount COIN = 100000000;

/** No amount larger than this (in satoshi) is valid.
 *
 * Note that this constant is *not* the total money supply, which in Bitcoin
 * currently happens to be less than 21,000,000 BTC for various reasons, but
 * rather a sanity check. As this sanity check is used by consensus-critical
 * validation code, the exact value of the MAX_MONEY constant is consensus
 * critical; in unusual circumstances like a(nother) overflow bug that allowed
 * for the creation of coins out of thin air modification could lead to a fork.
 * */
static constexpr CAmount MAX_MONEY = 21000000 * COIN;
inline bool MoneyRange(const CAmount& nValue) { return (nValue >= 0 && nValue <= MAX_MONEY); }

/** O Blockchain. The amount of a stabilization mint has no limit (decided 13
 *  December 2026). What remains is the number format: an amount is a 64-bit
 *  number, at most about 9.22 x 10^18 units (92 quadrillion O).
 *
 *  MAX_MONEY stays the limit of every single output and of the total of every
 *  ordinary transaction. It cannot simply be raised: inherited arithmetic
 *  relies on it (a fee is multiplied by 1,000 in a 64-bit number, fees of
 *  several transactions are added). So every payment remains an ordinary,
 *  spendable output.
 *
 *  The exception is the reward transaction of a block, which carries the
 *  block's mint: its outputs may total MAX_REWARD_TX_TOTAL. A block's mint, all
 *  currencies together, is at most MAX_BLOCK_MINT (90 quadrillion O), which
 *  leaves room for the miner's own outputs under the 64-bit range. */
static constexpr CAmount MAX_BLOCK_MINT = 9'000'000'000'000'000'000;
static constexpr CAmount MAX_REWARD_TX_TOTAL = MAX_BLOCK_MINT + MAX_MONEY;

#endif // BITCOIN_CONSENSUS_AMOUNT_H
