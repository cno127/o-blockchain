// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_MEASUREMENT_O_MEASUREMENT_PAY_H
#define BITCOIN_MEASUREMENT_O_MEASUREMENT_PAY_H

#include <consensus/amount.h>
#include <consensus/o_amount.h>

#include <array>
#include <cstdint>

/**
 * What a measurement and a validation are paid (issue #16, figures of
 * 20 December 2026).
 *
 *   paid amount = base amount x launch multiplier
 *
 * Base amounts, in O of the measured currency:
 *
 *                 measurement   validation
 *     online          12            7
 *     offline         20           20
 *
 * Launch multiplier ("form B"): it depends on the number of eligible users of
 * the currency, not on time. While a currency has few users each measurement
 * is paid more; the multiplier comes down to 1 as the users arrive.
 *
 * NOT DECIDED: the steps of the multiplier. LAUNCH_STEPS holds the examples
 * of the proposal (x4 under 1,000 users, x3 under 10,000, x2 under 100,000,
 * x1 from 100,000). They are one setting, to be replaced by the figures that
 * are decided.
 *
 * These are functions of their arguments only: no clock, no database. Nothing
 * on the chain calls them yet; which count of users a block passes (the pool
 * of the draw, or the highest number the currency ever reached) is for the
 * change that carries the payment in the block.
 */
namespace OMeasurementPay {

/** Base amounts (OAmount::O_COIN = 100 units). */
inline constexpr CAmount ONLINE_MEASUREMENT{12 * OAmount::O_COIN};
inline constexpr CAmount ONLINE_VALIDATION{7 * OAmount::O_COIN};
inline constexpr CAmount OFFLINE_MEASUREMENT{20 * OAmount::O_COIN};
inline constexpr CAmount OFFLINE_VALIDATION{20 * OAmount::O_COIN};

/** What is paid: the measurement, or the validation of somebody else's. */
enum class Work : uint8_t {
    MEASUREMENT,
    VALIDATION,
};

/** One step of the launch multiplier: `multiplier` while the currency has
 *  fewer than `users_below` eligible users. */
struct LaunchStep {
    int64_t users_below;
    int64_t multiplier;
};

/** The steps, smallest number of users first. EXAMPLES, not decided. */
inline constexpr std::array<LaunchStep, 3> LAUNCH_STEPS{{
    {1'000, 4},
    {10'000, 3},
    {100'000, 2},
}};

/** The multiplier once the last step is passed. */
inline constexpr int64_t LAUNCH_MULTIPLIER_AFTER{1};

/** The multiplier of a currency that has `eligible_users` eligible users. */
constexpr int64_t LaunchMultiplier(int64_t eligible_users)
{
    for (const LaunchStep& step : LAUNCH_STEPS) {
        if (eligible_users < step.users_below) return step.multiplier;
    }
    return LAUNCH_MULTIPLIER_AFTER;
}

/** The base amount of one piece of work. */
constexpr CAmount BaseAmount(Work work, bool offline)
{
    if (work == Work::VALIDATION) return offline ? OFFLINE_VALIDATION : ONLINE_VALIDATION;
    return offline ? OFFLINE_MEASUREMENT : ONLINE_MEASUREMENT;
}

/** What is paid for one piece of work in a currency that has
 *  `eligible_users` eligible users. */
constexpr CAmount PaidAmount(Work work, bool offline, int64_t eligible_users)
{
    return BaseAmount(work, offline) * LaunchMultiplier(eligible_users);
}

/** The table is in order: more users, never a higher multiplier, and never
 *  under the multiplier that follows the last step. */
constexpr bool LaunchStepsInOrder()
{
    int64_t users{0};
    int64_t multiplier{LAUNCH_STEPS[0].multiplier};
    for (const LaunchStep& step : LAUNCH_STEPS) {
        if (step.users_below <= users) return false;
        if (step.multiplier > multiplier || step.multiplier < LAUNCH_MULTIPLIER_AFTER) return false;
        users = step.users_below;
        multiplier = step.multiplier;
    }
    return LAUNCH_MULTIPLIER_AFTER >= 1;
}
static_assert(LaunchStepsInOrder(), "LAUNCH_STEPS: users rising, multipliers never rising, none under LAUNCH_MULTIPLIER_AFTER");

} // namespace OMeasurementPay

#endif // BITCOIN_MEASUREMENT_O_MEASUREMENT_PAY_H
