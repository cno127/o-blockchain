// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_MEASUREMENT_O_BLOCK_PAYMENTS_H
#define BITCOIN_MEASUREMENT_O_BLOCK_PAYMENTS_H

#include <consensus/amount.h>
#include <consensus/o_coinbase_pay.h>
#include <measurement/o_measurement_db.h>
#include <measurement/o_measurement_pay.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <uint256.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class BlockValidationState;
class CBlock;

namespace OConsensus {
class CIdentityUserDB;
}

/**
 * What a block owes for measurements (issue #16).
 *
 * Decided: a measurement is paid once it is validated; its validators are
 * paid too. The amounts are those of measurement/o_measurement_pay.h (base
 * amount x launch multiplier), in the O of the measured currency.
 *
 * A measurement is owed when an invited person made it, two of its invited
 * validators said yes (ValidationAccepts), and it was not paid. The database
 * keeps one small key per measurement owed (o_measurement_db.h,
 * ForEachPaymentDue), set and removed by every write and erase of the record.
 *
 * BlockPayments gives what the block after a state owes, from that state
 * alone: the identity database and the measurements as the block before left
 * them, and the time of that block. No clock, nothing from memory: every node
 * gets the same list.
 *
 * The block carries them as outputs of its reward transaction
 * (consensus/o_coinbase_pay.h), after the mint and the invitations. The miner
 * adds PaymentOutputs(BlockPayments(...)); every node computes the same list
 * and refuses a block that carries anything else (CheckBlockPayments, called
 * by ConnectBlock). The node that puts the block on the chain marks the
 * measurements of that list paid (PaidMeasurements; consensus/o_block_undo.cpp),
 * and takes the mark off when the block leaves the chain.
 *
 * Readings taken here, NOT decided:
 *   - who is paid: the measurer, and the validators who said yes. A validator
 *     who said no to a measurement that two others accepted is not paid. A
 *     measurement its validators refused pays nobody, its validators included;
 *   - the number of users of the launch multiplier is the pool of eligible
 *     users of the currency at the block before (the pool the draw of the
 *     invitations reads), not the highest number the currency ever reached;
 *   - a currency whose pool is under the minimum of the network, or empty, is
 *     still paid for the work done (multiplier of the smallest number);
 *   - at most PAID_MEASUREMENTS_MAX_PER_BLOCK measurements a block, the one
 *     measured first first, never a part of one; the others wait for the
 *     next block.
 */
namespace OMeasurement {

/** Most measurements one block pays (each brings at most three payments:
 *  the measurer and two validators). A setting, not a decided number. */
inline constexpr int PAID_MEASUREMENTS_MAX_PER_BLOCK{500};

/** One payment a block owes. */
struct MeasurementPayment {
    uint256 measurement_id;
    std::string o_currency;                                         //!< "OUSD": the payment is in this currency
    CPubKey payee;
    OMeasurementPay::Work work{OMeasurementPay::Work::MEASUREMENT}; //!< paid as the measurer or as a validator
    bool offline{false};
    CAmount amount{0};

    friend bool operator==(const MeasurementPayment&, const MeasurementPayment&) = default;
};

/** The payments of one measurement owed, in a currency that has
 *  `eligible_users` eligible users: the measurer first, then the validators
 *  who said yes, in the order their answers were read, at most
 *  VALIDATORS_PER_MEASUREMENT of them: a block never carries more than three
 *  payments for one measurement. Pure. */
std::vector<MeasurementPayment> PaymentsOf(const CMeasurementDB::PaymentDue& due, int64_t eligible_users);

/** What the block after this state owes: the payments of the measurements
 *  owed, the one measured first first, for at most
 *  PAID_MEASUREMENTS_MAX_PER_BLOCK measurements. `previous_block_time` is the
 *  time of the block before; nothing without one. */
std::vector<MeasurementPayment> BlockPayments(const OConsensus::CIdentityUserDB& identity_db,
                                              const CMeasurementDB& measurement_db, int64_t previous_block_time);

/** The measurements BlockPayments pays for the same state, in the same
 *  order: what the node marks paid when the block joins the chain. */
std::vector<std::pair<uint256, MeasurementType>> PaidMeasurements(const CMeasurementDB& measurement_db, int64_t previous_block_time);

/** The outputs that carry these payments on a reward transaction
 *  (consensus/o_coinbase_pay.h): one group per currency, the currencies in
 *  the order of their codes; inside a group the payments keep their order.
 *  Each payment goes to the key of its payee (pay to key hash). */
std::vector<CTxOut> PaymentOutputs(const std::vector<MeasurementPayment>& payments);

/** The payment outputs of the block after this node's state. Nothing when a
 *  database is missing. */
std::vector<CTxOut> ExpectedPaymentOutputs(int64_t previous_block_time);

/** Check the payments a block carries.
 *
 *  Their form is always checked (reason bad-o-pay-malformed). When `recompute`
 *  is true they must also be the ones this node computes from the state after
 *  the block before (reason bad-o-pay-mismatch); it is false for a block this
 *  node has already applied, whose state is gone (same exception as the mint
 *  and the invitations). `pay` receives what was read: its `total` is what
 *  the payments create, which is not the miner's. */
bool CheckBlockPayments(const CBlock& block, int64_t previous_block_time, bool recompute,
                        OConsensus::CoinbasePay& pay, BlockValidationState& state);

} // namespace OMeasurement

#endif // BITCOIN_MEASUREMENT_O_BLOCK_PAYMENTS_H
