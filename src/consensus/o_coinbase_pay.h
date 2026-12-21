// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_O_COINBASE_PAY_H
#define BITCOIN_CONSENSUS_O_COINBASE_PAY_H

#include <consensus/amount.h>
#include <primitives/transaction.h>
#include <script/script.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

/**
 * Issue #16: how a block carries the payments of measurers and validators.
 *
 * Like the mint (consensus/o_coinbase_mint.h), they travel as extra outputs
 * of the block's reward transaction, in ONE run of consecutive outputs made
 * of one group per currency paid, the currencies in the order of their codes:
 *
 *     marker   value 0, script  OP_RETURN "OPAY" <currency> <count>
 *     payment  x count          value > 0, any script
 *
 * The marker says in which currency the payments of its group are and how
 * many follow it, so the run can be read from the transaction alone.
 *
 * These functions are pure: they read a transaction and nothing else. Nothing
 * on the chain calls them yet.
 */
namespace OConsensus {

/** Most payments one block may carry, all currencies together: three for
 *  each of the measurements a block pays (the measurer and two validators). */
inline constexpr int PAY_OUTPUTS_PER_BLOCK{1500};

/** Most currency groups of one run (one per currency; 142 exist). */
inline constexpr int PAY_GROUPS_PER_BLOCK{256};

/** The marker that opens the group of one currency ("OUSD"). */
CScript PayMarkerScript(const std::string& currency, uint32_t count);

enum class PayMarkerKind {
    NOT_A_MARKER, //!< an ordinary output
    MARKER,       //!< a well-formed marker
    MALFORMED,    //!< starts like a marker and is not one
};

/** Read a script as a marker. `currency` and `count` are set for MARKER. */
PayMarkerKind ReadPayMarker(const CScript& script, std::string& currency, uint32_t& count);

/** The payments carried by a reward transaction. */
struct CoinbasePay {
    bool well_formed{true};
    std::vector<CTxOut> outputs;                          //!< the run: markers and payments, in order
    std::vector<bool> is_pay;                             //!< per output of the transaction
    CAmount total{0};                                     //!< coins the payments create
    std::vector<std::pair<std::string, uint32_t>> groups; //!< currency, number of payments
};

/** Read the payments of a reward transaction from its outputs alone. */
CoinbasePay ReadCoinbasePay(const std::vector<CTxOut>& vout);

/** The run of outputs for these payments: for each currency, its marker then
 *  its payments. The currencies must be given in the order of their codes,
 *  each once; a currency without a payment gives nothing. */
std::vector<CTxOut> BuildPayOutputs(const std::vector<std::pair<std::string, std::vector<CTxOut>>>& payments_by_currency);

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_O_COINBASE_PAY_H
