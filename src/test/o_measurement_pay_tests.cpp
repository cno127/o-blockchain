// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// What a measurement and a validation are paid: the four base amounts and
// the launch multiplier (issue #16, figures of 20 December 2026).

#include <measurement/o_measurement_pay.h>

#ifndef O_PAY_STANDALONE
#include <measurement/measurement_system.h>
#endif

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <limits>

using OMeasurementPay::BaseAmount;
using OMeasurementPay::LaunchMultiplier;
using OMeasurementPay::PaidAmount;
using OMeasurementPay::Work;

BOOST_AUTO_TEST_SUITE(o_measurement_pay_tests)

BOOST_AUTO_TEST_CASE(the_four_base_amounts)
{
    // In units: 100 units = 1 O.
    BOOST_CHECK_EQUAL(BaseAmount(Work::MEASUREMENT, /*offline=*/false), 1200);
    BOOST_CHECK_EQUAL(BaseAmount(Work::VALIDATION, /*offline=*/false), 700);
    BOOST_CHECK_EQUAL(BaseAmount(Work::MEASUREMENT, /*offline=*/true), 2000);
    BOOST_CHECK_EQUAL(BaseAmount(Work::VALIDATION, /*offline=*/true), 2000);
}

BOOST_AUTO_TEST_CASE(the_multiplier_at_each_step)
{
    BOOST_CHECK_EQUAL(LaunchMultiplier(0), 4);
    BOOST_CHECK_EQUAL(LaunchMultiplier(1), 4);
    BOOST_CHECK_EQUAL(LaunchMultiplier(999), 4);
    BOOST_CHECK_EQUAL(LaunchMultiplier(1'000), 3);
    BOOST_CHECK_EQUAL(LaunchMultiplier(9'999), 3);
    BOOST_CHECK_EQUAL(LaunchMultiplier(10'000), 2);
    BOOST_CHECK_EQUAL(LaunchMultiplier(99'999), 2);
    BOOST_CHECK_EQUAL(LaunchMultiplier(100'000), 1);
    BOOST_CHECK_EQUAL(LaunchMultiplier(100'001), 1);
    BOOST_CHECK_EQUAL(LaunchMultiplier(std::numeric_limits<int64_t>::max()), 1);
    // A count under zero is no count: the first step.
    BOOST_CHECK_EQUAL(LaunchMultiplier(-1), 4);
    BOOST_CHECK_EQUAL(LaunchMultiplier(std::numeric_limits<int64_t>::min()), 4);
}

BOOST_AUTO_TEST_CASE(paid_is_base_times_multiplier)
{
    // 500 users: x4.
    BOOST_CHECK_EQUAL(PaidAmount(Work::MEASUREMENT, false, 500), 4800);
    BOOST_CHECK_EQUAL(PaidAmount(Work::VALIDATION, false, 500), 2800);
    BOOST_CHECK_EQUAL(PaidAmount(Work::MEASUREMENT, true, 500), 8000);
    BOOST_CHECK_EQUAL(PaidAmount(Work::VALIDATION, true, 500), 8000);
    // 5,000 users: x3.
    BOOST_CHECK_EQUAL(PaidAmount(Work::MEASUREMENT, false, 5'000), 3600);
    BOOST_CHECK_EQUAL(PaidAmount(Work::VALIDATION, false, 5'000), 2100);
    BOOST_CHECK_EQUAL(PaidAmount(Work::MEASUREMENT, true, 5'000), 6000);
    BOOST_CHECK_EQUAL(PaidAmount(Work::VALIDATION, true, 5'000), 6000);
    // 50,000 users: x2.
    BOOST_CHECK_EQUAL(PaidAmount(Work::MEASUREMENT, false, 50'000), 2400);
    BOOST_CHECK_EQUAL(PaidAmount(Work::VALIDATION, false, 50'000), 1400);
    BOOST_CHECK_EQUAL(PaidAmount(Work::MEASUREMENT, true, 50'000), 4000);
    BOOST_CHECK_EQUAL(PaidAmount(Work::VALIDATION, true, 50'000), 4000);
    // 500,000 users: the base amount.
    BOOST_CHECK_EQUAL(PaidAmount(Work::MEASUREMENT, false, 500'000), 1200);
    BOOST_CHECK_EQUAL(PaidAmount(Work::VALIDATION, false, 500'000), 700);
    BOOST_CHECK_EQUAL(PaidAmount(Work::MEASUREMENT, true, 500'000), 2000);
    BOOST_CHECK_EQUAL(PaidAmount(Work::VALIDATION, true, 500'000), 2000);
}

BOOST_AUTO_TEST_CASE(more_users_never_pays_more)
{
    for (const Work work : {Work::MEASUREMENT, Work::VALIDATION}) {
        for (const bool offline : {false, true}) {
            CAmount before{PaidAmount(work, offline, 0)};
            for (int64_t users = 1; users <= 200'000; ++users) {
                const CAmount now{PaidAmount(work, offline, users)};
                BOOST_REQUIRE(now <= before);
                BOOST_REQUIRE(now >= BaseAmount(work, offline));
                before = now;
            }
            BOOST_CHECK_EQUAL(before, BaseAmount(work, offline));
        }
    }
}

BOOST_AUTO_TEST_CASE(the_steps_are_in_order)
{
    BOOST_CHECK(OMeasurementPay::LaunchStepsInOrder());
    BOOST_CHECK_EQUAL(OMeasurementPay::LAUNCH_STEPS.size(), 3U);
    BOOST_CHECK_EQUAL(OMeasurementPay::LAUNCH_MULTIPLIER_AFTER, 1);
}

#ifndef O_PAY_STANDALONE
// The older function that shows a reward reads the same base amounts (the
// figures 50 / 10 / 80 are gone). Reputation 1.0 = the amount itself.
BOOST_AUTO_TEST_CASE(the_older_function_reads_the_same_amounts)
{
    using OMeasurement::MeasurementType;
    const OMeasurement::MeasurementSystem& system{OMeasurement::g_measurement_system};
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::ONLINE_WATER_PRICE_MEASUREMENT, 1.0), 1200);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::ONLINE_EXCHANGE_RATE_MEASUREMENT, 1.0), 1200);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::OFFLINE_WATER_PRICE_MEASUREMENT, 1.0), 2000);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::OFFLINE_EXCHANGE_RATE_MEASUREMENT, 1.0), 2000);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::ONLINE_WATER_PRICE_VALIDATION, 1.0), 700);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::ONLINE_EXCHANGE_VALIDATION, 1.0), 700);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::WATER_PRICE_OFFLINE_VALIDATION, 1.0), 2000);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::EXCHANGE_RATE_OFFLINE_VALIDATION, 1.0), 2000);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::WATER_PRICE, 1.0), 1200);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::EXCHANGE_RATE, 1.0), 1200);
    BOOST_CHECK_EQUAL(system.CalculateReward(MeasurementType::URL_SUBMISSION, 1.0), 2000);
}
#endif

BOOST_AUTO_TEST_SUITE_END()
