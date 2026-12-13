// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_O_STABILITY_H
#define BITCOIN_CONSENSUS_O_STABILITY_H

#include <consensus/amount.h>

#include <cstddef>
#include <vector>

namespace OConsensus {

namespace StabilizationConfig {
/** How far a currency may sit from its reference and still be stable.
 *
 *  The reference is the measured water price: for a currency with a fiat
 *  currency, the O-to-fiat rate against the water price in that fiat; for a
 *  currency whose fiat has disappeared, the water price measured in O against 1.
 *
 *  5% for now (decided 12 December 2026). It is meant to become the margin of
 *  error of the water price average, to be computed once measurements flow.
 *  Every place that judges stability reads this one value. */
inline constexpr double STABILITY_THRESHOLD = 0.05;
} // namespace StabilizationConfig

/** Coins created for an unstable currency (decided 12 December 2026):
 *
 *    coins = volume x gap,   gap = |theoretical - measured| / theoretical
 *
 *  The gap is a percentage of the theoretical rate. No other factor, no floor,
 *  no ceiling of the rule's own (decided 13 December 2026: no limit). The
 *  result stops at MAX_BLOCK_MINT, what the 64-bit number format leaves room
 *  for in one block (consensus/amount.h): past the range of the number the
 *  conversion would be undefined. Floating point here is issue #6. */
inline CAmount MintForGap(CAmount volume, double relative_gap)
{
    if (volume <= 0 || !(relative_gap > 0.0)) return 0;
    const double coins{static_cast<double>(volume) * relative_gap};
    if (!(coins < static_cast<double>(MAX_BLOCK_MINT))) return MAX_BLOCK_MINT;
    return static_cast<CAmount>(coins);
}

/** Shares of a mint: the whole of `total` and nothing else is paid.
 *
 *  Equal shares; the units left by the division go one each to the first
 *  recipients, in the order they were drawn. When there are fewer units than
 *  recipients, the first `total` recipients receive one unit each.
 *  Returns one share per paid recipient (possibly fewer than `recipients`). */
inline std::vector<CAmount> SplitMint(CAmount total, size_t recipients)
{
    std::vector<CAmount> shares;
    if (total <= 0 || recipients == 0) return shares;
    const CAmount count{static_cast<CAmount>(recipients) < total ? static_cast<CAmount>(recipients) : total};
    const CAmount base{total / count};
    const CAmount left{total % count};
    shares.reserve(count);
    for (CAmount i = 0; i < count; ++i) shares.push_back(base + (i < left ? 1 : 0));
    return shares;
}

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_O_STABILITY_H
