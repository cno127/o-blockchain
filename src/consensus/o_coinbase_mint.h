// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_O_COINBASE_MINT_H
#define BITCOIN_CONSENSUS_O_COINBASE_MINT_H

#include <consensus/amount.h>
#include <primitives/transaction.h>
#include <script/script.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

/**
 * Issue #16: how a block carries the coins the protocol creates.
 *
 * Decided 12 December 2026: a mint travels as extra outputs of the block's
 * reward transaction (the coinbase), the one transaction of a block that
 * creates coins. Nothing is created outside the block.
 *
 * Layout. The mint is ONE run of consecutive outputs of the reward
 * transaction, made of one group per currency that causes a mint:
 *
 *     marker   value 0, script  OP_RETURN "OMNT" <currency> <count>
 *     payment  x count          value > 0, any script
 *
 * The marker says which currency the group stabilizes and how many payments
 * follow it, so the mint can be read from the transaction alone. Every other
 * output of the reward transaction belongs to the miner.
 *
 * Rules checked when a block joins the chain:
 *  - the run is well formed (CoinbaseMint::well_formed);
 *  - it is, output for output, the mint every node computes for that block
 *    (missing, unexpected or different: the block is refused);
 *  - the miner's own outputs do not exceed fees + subsidy. The mint is not
 *    counted in that limit and the miner cannot take any of it.
 *
 * These functions are pure: they read a transaction and nothing else.
 */
namespace OConsensus {

/** Most payments one block's mint may hold, all currencies together.
 *
 *  A payment to a key hash weighs 136 units of the 4,000,000 a block may weigh
 *  and counts 4 of the 80,000 signature-operation units a block may hold, so
 *  20,000 payments would already fill a block. 5,000 take a sixth of the
 *  weight and a quarter of the signature operations, and leave the rest to
 *  transactions. When several currencies cause a mint in the same block the
 *  number is shared equally between them.
 *
 *  The AMOUNT of a mint has no limit (decided 13 December 2026). A payment is
 *  an ordinary output and holds at most MAX_MONEY (21 trillion O), so a share
 *  above that is paid as several payments to the same recipient, and the
 *  recipients are fewer so that the payments still fit. What a block can carry
 *  is then MAX_BLOCK_MINT (90 quadrillion O, the 64-bit number format), shared
 *  equally between the currencies that cause a mint in that block. */
inline constexpr int MINT_OUTPUTS_PER_BLOCK{5000};

/** Most currency groups one mint may hold (one per currency; 142 exist). */
inline constexpr int MINT_GROUPS_PER_BLOCK{256};

/** What the miner sets aside in a block where a mint is due, before choosing
 *  transactions: the largest mint, as weight and as signature operations. */
inline constexpr int64_t MINT_RESERVED_WEIGHT{4 * (MINT_OUTPUTS_PER_BLOCK * 34 + MINT_GROUPS_PER_BLOCK * 32)};
inline constexpr int64_t MINT_RESERVED_SIGOPS_COST{4 * MINT_OUTPUTS_PER_BLOCK};

/** The marker that opens the group of one currency. */
CScript MintMarkerScript(const std::string& currency, uint32_t count);

enum class MintMarkerKind {
    NOT_A_MARKER, //!< an ordinary output
    MARKER,       //!< a well-formed marker
    MALFORMED,    //!< starts like a marker and is not one
};

/** Read a script as a marker. `currency` and `count` are set for MARKER. */
MintMarkerKind ReadMintMarker(const CScript& script, std::string& currency, uint32_t& count);

/** The mint carried by a reward transaction. */
struct CoinbaseMint {
    bool well_formed{true};
    std::vector<CTxOut> outputs;                              //!< the run: markers and payments, in order
    std::vector<bool> is_mint;                                //!< per output of the transaction
    CAmount total{0};                                         //!< coins the mint creates
    CAmount miner_value{0};                                   //!< value of every other output
    std::vector<std::pair<std::string, uint32_t>> groups;     //!< currency, number of payments
};

/** Read the mint of a reward transaction from its outputs alone. */
CoinbaseMint ReadCoinbaseMint(const std::vector<CTxOut>& vout);

/** The run of outputs for these payments: for each currency, its marker then
 *  its payments. A currency without a payment gives nothing. */
std::vector<CTxOut> BuildMintOutputs(const std::vector<std::pair<std::string, std::vector<CTxOut>>>& payments_by_currency);

/** Check the mint of a reward transaction.
 *
 *  `expected` is the mint every node computes for the block, or nullptr when
 *  it cannot be computed (a block this node has already accepted is read
 *  again: the state it was checked against is gone). The form is checked in
 *  both cases. Returns false with a reason:
 *    bad-o-mint-malformed   the run is not well formed
 *    bad-o-mint-missing     a mint is due and the block carries none
 *    bad-o-mint-unexpected  the block carries a mint and none is due
 *    bad-o-mint-mismatch    the mint differs from the one computed */
bool CheckCoinbaseMint(const CTransaction& coinbase, const std::vector<CTxOut>* expected,
                       CoinbaseMint& mint, std::string& reject_reason);

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_O_COINBASE_MINT_H
