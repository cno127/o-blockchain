// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <measurement/o_block_payments.h>

#include <addresstype.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_coinbase_pay.h>
#include <measurement/o_invitation_draw.h>

#include <map>

namespace OMeasurement {

std::vector<MeasurementPayment> PaymentsOf(const CMeasurementDB::PaymentDue& due, int64_t eligible_users)
{
    using OMeasurementPay::PaidAmount;
    using OMeasurementPay::Work;
    std::vector<MeasurementPayment> payments;
    payments.reserve(1 + due.validators.size());
    payments.push_back({due.measurement_id, due.o_currency, due.measurer, Work::MEASUREMENT, due.offline,
                        PaidAmount(Work::MEASUREMENT, due.offline, eligible_users)});
    for (const CPubKey& validator : due.validators) {
        payments.push_back({due.measurement_id, due.o_currency, validator, Work::VALIDATION, due.offline,
                            PaidAmount(Work::VALIDATION, due.offline, eligible_users)});
    }
    return payments;
}

std::vector<MeasurementPayment> BlockPayments(const OConsensus::CIdentityUserDB& identity_db,
                                              const CMeasurementDB& measurement_db, int64_t previous_block_time)
{
    if (previous_block_time <= 0) return {};
    const auto pools{EligibleMeasurersByCurrency(identity_db, previous_block_time)};
    std::vector<MeasurementPayment> payments;
    int measurements{0};
    measurement_db.ForEachPaymentDue([&](const CMeasurementDB::PaymentDue& due) {
        if (measurements >= PAID_MEASUREMENTS_MAX_PER_BLOCK) return false;
        ++measurements;
        const auto pool{pools.find(due.o_currency)};
        const int64_t eligible_users{pool == pools.end() ? 0 : static_cast<int64_t>(pool->second.size())};
        for (MeasurementPayment& payment : PaymentsOf(due, eligible_users)) payments.push_back(std::move(payment));
        return true;
    });
    return payments;
}

static_assert(OConsensus::PAY_OUTPUTS_PER_BLOCK == 3 * PAID_MEASUREMENTS_MAX_PER_BLOCK,
              "a block carries the three payments of every measurement it pays");

std::vector<CTxOut> PaymentOutputs(const std::vector<MeasurementPayment>& payments)
{
    std::map<std::string, std::vector<CTxOut>> by_currency;
    for (const MeasurementPayment& payment : payments) {
        by_currency[payment.o_currency].emplace_back(payment.amount, GetScriptForDestination(PKHash(payment.payee)));
    }
    return OConsensus::BuildPayOutputs({by_currency.begin(), by_currency.end()});
}

} // namespace OMeasurement
