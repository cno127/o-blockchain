// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <measurement/o_block_payments.h>

#include <addresstype.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_coinbase_pay.h>
#include <consensus/validation.h>
#include <measurement/o_invitation_draw.h>
#include <primitives/block.h>
#include <tinyformat.h>

#include <algorithm>
#include <functional>
#include <map>

namespace OMeasurement {

std::vector<MeasurementPayment> PaymentsOf(const CMeasurementDB::PaymentDue& due, int64_t eligible_users)
{
    using OMeasurementPay::PaidAmount;
    using OMeasurementPay::Work;
    std::vector<MeasurementPayment> payments;
    const size_t paid_validators{std::min(due.validators.size(), static_cast<size_t>(VALIDATORS_PER_MEASUREMENT))};
    payments.reserve(1 + paid_validators);
    payments.push_back({due.measurement_id, due.o_currency, due.measurer, Work::MEASUREMENT, due.offline,
                        PaidAmount(Work::MEASUREMENT, due.offline, eligible_users)});
    for (size_t i = 0; i < paid_validators; ++i) {
        payments.push_back({due.measurement_id, due.o_currency, due.validators[i], Work::VALIDATION, due.offline,
                            PaidAmount(Work::VALIDATION, due.offline, eligible_users)});
    }
    return payments;
}

/** The measurements one block pays: the one walk BlockPayments and
 *  PaidMeasurements share, so that what is marked paid is what was paid. */
static void ForEachMeasurementPaid(const CMeasurementDB& measurement_db, const std::function<void(const CMeasurementDB::PaymentDue&)>& visit)
{
    int measurements{0};
    measurement_db.ForEachPaymentDue([&](const CMeasurementDB::PaymentDue& due) {
        if (measurements >= PAID_MEASUREMENTS_MAX_PER_BLOCK) return false;
        ++measurements;
        visit(due);
        return true;
    });
}

std::vector<MeasurementPayment> BlockPayments(const OConsensus::CIdentityUserDB& identity_db,
                                              const CMeasurementDB& measurement_db, int64_t previous_block_time)
{
    if (previous_block_time <= 0) return {};
    const auto pools{EligibleMeasurersByCurrency(identity_db, previous_block_time)};
    std::vector<MeasurementPayment> payments;
    ForEachMeasurementPaid(measurement_db, [&](const CMeasurementDB::PaymentDue& due) {
        const auto pool{pools.find(due.o_currency)};
        const int64_t eligible_users{pool == pools.end() ? 0 : static_cast<int64_t>(pool->second.size())};
        for (MeasurementPayment& payment : PaymentsOf(due, eligible_users)) payments.push_back(std::move(payment));
    });
    return payments;
}

std::vector<std::pair<uint256, MeasurementType>> PaidMeasurements(const CMeasurementDB& measurement_db, int64_t previous_block_time)
{
    std::vector<std::pair<uint256, MeasurementType>> measurements;
    if (previous_block_time <= 0) return measurements;
    ForEachMeasurementPaid(measurement_db, [&](const CMeasurementDB::PaymentDue& due) {
        measurements.emplace_back(due.measurement_id, due.type);
    });
    return measurements;
}

static_assert(OConsensus::PAY_OUTPUTS_PER_BLOCK == (1 + VALIDATORS_PER_MEASUREMENT) * PAID_MEASUREMENTS_MAX_PER_BLOCK,
              "a block carries the payments of every measurement it pays: the measurer and two validators");

std::vector<CTxOut> PaymentOutputs(const std::vector<MeasurementPayment>& payments)
{
    std::map<std::string, std::vector<CTxOut>> by_currency;
    for (const MeasurementPayment& payment : payments) {
        by_currency[payment.o_currency].emplace_back(payment.amount, GetScriptForDestination(PKHash(payment.payee)));
    }
    return OConsensus::BuildPayOutputs({by_currency.begin(), by_currency.end()});
}

std::vector<CTxOut> ExpectedPaymentOutputs(int64_t previous_block_time)
{
    if (!OConsensus::g_brightid_db || !g_measurement_db) return {};
    return PaymentOutputs(BlockPayments(*OConsensus::g_brightid_db, *g_measurement_db, previous_block_time));
}

bool CheckBlockPayments(const CBlock& block, int64_t previous_block_time, bool recompute,
                        OConsensus::CoinbasePay& pay, BlockValidationState& state)
{
    pay = OConsensus::CoinbasePay{};
    if (block.vtx.empty() || !block.vtx[0] || !block.vtx[0]->IsCoinBase()) {
        pay.well_formed = false;
        if (state.IsValid()) state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-o-pay-malformed", "no reward transaction");
        return false;
    }
    pay = OConsensus::ReadCoinbasePay(block.vtx[0]->vout);
    if (!pay.well_formed) {
        if (state.IsValid()) {
            state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-o-pay-malformed",
                          "the payments of measurements in the reward transaction cannot be read");
        }
        return false;
    }
    if (!recompute) return true;
    const std::vector<CTxOut> expected{ExpectedPaymentOutputs(previous_block_time)};
    if (pay.outputs == expected) return true;
    if (state.IsValid()) {
        state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-o-pay-mismatch",
                      strprintf("payments of measurements in the reward transaction: %d outputs carried, %d expected",
                                static_cast<int>(pay.outputs.size()), static_cast<int>(expected.size())));
    }
    return false;
}

} // namespace OMeasurement
