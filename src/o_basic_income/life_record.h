// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_O_BASIC_INCOME_LIFE_RECORD_H
#define BITCOIN_O_BASIC_INCOME_LIFE_RECORD_H

#include <o_basic_income/accrual.h>

#include <cstdint>
#include <string>
#include <vector>

/**
 * Basic income, part 2: the record of a life, as an identity record would
 * hold it, and the events that change it.
 *
 * Still plain arithmetic: no block, no database, no clock, no signature.
 * The caller supplies every time; on a chain that is the time of the block
 * that carries the event.
 *
 * Rules, continuing the list of accrual.h:
 *
 *  R9   Of a birth date the record keeps one number, the first month: the
 *       first month whose first day the person was alive (the birth month for
 *       a birth on day 1, the next month otherwise). Every rule of accrual.h
 *       depends on the birth date through that number only, so the day of
 *       birth is not published. (decided 12 December 2026: month, not date)
 *  R10  A verified period starts at the time the event is accepted, never at
 *       a time claimed inside it: a late registration cannot be backdated.
 *  R11  A verification accepted while a period is open, or at the very second
 *       it ends, extends that period to the later of the two end times. One
 *       accepted after the end opens a new period; the gap is not paid.
 *  R12  An end event (liveness lost, verification withdrawn) closes the open
 *       period at the time it is accepted. It cannot reach into the past. A
 *       later verification opens a new period.
 *  R13  Events are applied in time order: one older than the last accepted
 *       event is refused.
 *  R14  A month is paid when the person is verified at 00:00:00 UTC of its
 *       first day.
 *  R15  A death is final. It closes the open period at the time it is
 *       accepted, it can be recorded when no period is open, and every later
 *       event on the record is refused: no verification reopens the payments.
 *       (decided 12 December 2026: a death cannot be undone)
 *
 * Who may issue an end event or a death, and on what evidence, is the liveness
 * protocol (for now a mix of social validation): not in this file. Because a
 * death is final, the evidence it asks for is the safeguard against a wrong
 * declaration.
 */
namespace OBasicIncome {

/** Times are seconds since 1970-01-01 00:00:00 UTC, as a block carries them. */
inline constexpr int64_t MIN_TIME{0};
/** 9999-12-31 00:00:00 UTC. Also stands for "no end". */
inline constexpr int64_t MAX_TIME{253402214400};

inline constexpr MonthIndex MIN_MONTH{MIN_YEAR * 12};
inline constexpr MonthIndex MAX_MONTH{MAX_YEAR * 12 + 11};

/** Rule R9. The date must be valid. */
MonthIndex FirstMonthOf(const Date& birth);

/** 00:00:00 UTC of the first day of a month, in seconds since 1970 (negative before). */
int64_t TimeOfFirstDay(MonthIndex m);

/** A verified period in seconds: from <= t < until. */
struct TimeSpan {
    int64_t from{0};
    int64_t until{0};

    friend bool operator==(const TimeSpan& a, const TimeSpan& b) = default;
};

struct LifeRecord {
    MonthIndex first_month{0};       //!< rule R9
    std::string birth_currency;      //!< fixed for life
    std::vector<TimeSpan> verified;  //!< in time order, not overlapping
    int64_t last_event{MIN_TIME};    //!< time of the last accepted event
    bool deceased{false};            //!< rule R15; the death is then the last event

    friend bool operator==(const LifeRecord& a, const LifeRecord& b) = default;
};

enum class RecordCheck {
    OK,
    BAD_FIRST_MONTH,
    BAD_CURRENCY,
    BAD_SPAN,           //!< a time out of range, or until not after from
    SPANS_NOT_ORDERED,
    BAD_LAST_EVENT,     //!< out of range, or before the start of the last period
    BAD_DEATH,          //!< deceased, with a period that runs past the death
};

RecordCheck CheckRecord(const LifeRecord& r);

enum class Applied {
    OK,
    BAD_TIME,       //!< a time out of range
    BAD_PERIOD,     //!< the end is not after the start
    OUT_OF_ORDER,   //!< older than the last accepted event (rule R13)
    NOT_VERIFIED,   //!< nothing to end: no period is open at that time
    DECEASED,       //!< a death is recorded: the record takes no more events (rule R15)
};

/** A verification accepted at time `at`, valid until `until` (MAX_TIME = no end).
 *  The record is unchanged unless the answer is OK. */
Applied ApplyVerified(LifeRecord& r, int64_t at, int64_t until);

/** The end of the open period, accepted at time `at`.
 *  The record is unchanged unless the answer is OK. */
Applied ApplyEnded(LifeRecord& r, int64_t at);

/** A death, accepted at time `at` (rule R15). Final.
 *  The record is unchanged unless the answer is OK. */
Applied ApplyDeath(LifeRecord& r, int64_t at);

/** True when time t lies inside a verified period. */
bool IsVerifiedAt(const LifeRecord& r, int64_t t);

/** The payment of one month, read from the record directly (rule R14). */
Payment PaymentFor(const LifeRecord& r, MonthIndex m);

/** The same life as accrual.h reads it: a birth on the first day of the first
 *  month, and periods in whole days. The record must pass CheckRecord; the
 *  result passes CheckPerson. */
Person ToPerson(const LifeRecord& r);

} // namespace OBasicIncome

#endif // BITCOIN_O_BASIC_INCOME_LIFE_RECORD_H
