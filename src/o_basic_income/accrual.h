// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_O_BASIC_INCOME_ACCRUAL_H
#define BITCOIN_O_BASIC_INCOME_ACCRUAL_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

/**
 * Basic income, part 1: what a person is owed.
 *
 * Pure arithmetic on whole numbers and calendar dates. No block, no database,
 * no clock, no floating point: the same inputs give the same answer on every
 * machine. Nothing here creates a coin; carrying the result into a block is a
 * later step.
 *
 * Rules, each one with its source:
 *
 *  R1  One payment per person on the first day of each calendar month (UTC).
 *      (basic income article, "Remittance Date")
 *  R2  A month is paid only if its first day lies inside a span during which
 *      the person was verified as a living human. No back payment for a month
 *      outside every span: not before registration, not during a lapse.
 *      (article: "No back payment supported"; a lapse is treated the same way,
 *      which is a reading, see the pull request)
 *  R3  The first payment is the first day of a month on or after the birth
 *      date.
 *  R4  The amount is 420 O while the person is under 18 on the payment day
 *      and 700 O from 18 on. Both are constants for now.
 *  R5  The amount is denominated in the person's birth currency and is never
 *      converted. (immigration article, "The Birth Currency Principle")
 *  R6  A payment received under 18 is locked. A payment received from 18 on
 *      is spendable at once.
 *  R7  The locked total is released in RELEASE_PARTS equal monthly parts, on
 *      the first day of each month from the first payment day at 18 or over
 *      to the last one before 40. After n release days the released amount is
 *      floor(locked_total * n / RELEASE_PARTS), so the parts differ by at most
 *      one unit and the last part releases the exact remainder.
 *  R8  The release follows the calendar only. Whether a lapse of verification
 *      or a death pauses it is not decided; this file does not pause it.
 *
 * Who decides that a person is alive (the liveness protocol, for now a mix of
 * social validation) is outside this file: it arrives as the verified spans.
 * Custodians are not modelled.
 */
namespace OBasicIncome {

/** Amounts are whole units, 100 units per O (issue #22). */
using Units = int64_t;

inline constexpr Units UNITS_PER_O{100};
inline constexpr Units MONTHLY_UNDER_SPEND_AGE{420 * UNITS_PER_O};
inline constexpr Units MONTHLY_FROM_SPEND_AGE{700 * UNITS_PER_O};
inline constexpr int SPEND_AGE_YEARS{18};
inline constexpr int RELEASE_END_AGE_YEARS{40};
inline constexpr int RELEASE_PARTS{(RELEASE_END_AGE_YEARS - SPEND_AGE_YEARS) * 12};

/** Accepted calendar years. */
inline constexpr int MIN_YEAR{1900};
inline constexpr int MAX_YEAR{9999};

/** A calendar date, UTC, proleptic Gregorian. */
struct Date {
    int year{0};
    int month{0}; //!< 1 to 12
    int day{0};   //!< 1 to 31

    friend bool operator==(const Date& a, const Date& b) = default;
};

/** True when a is before b. */
bool Before(const Date& a, const Date& b);

/** True for a real calendar date inside the accepted years. */
bool IsValidDate(const Date& d);

/** A calendar month as one number: year * 12 + (month - 1). */
using MonthIndex = int32_t;

MonthIndex MonthOf(const Date& d);
MonthIndex MonthOf(int year, int month);
Date FirstDayOf(MonthIndex m);

/** The date (UTC) of a time in seconds since 1970-01-01, as a block carries it. */
Date DateOfUnixTime(int64_t seconds);

/** A period during which the person was verified alive: from <= day < until. */
struct VerifiedSpan {
    Date from;
    Date until;
};

struct Person {
    Date birth;
    std::string birth_currency;         //!< for example "OUSD"; fixed for life
    std::vector<VerifiedSpan> verified; //!< in time order, not overlapping
};

enum class Check {
    OK,
    BAD_BIRTH_DATE,
    BAD_CURRENCY,
    BAD_SPAN_DATE,      //!< a span holds an invalid date
    EMPTY_SPAN,         //!< until is not after from
    SPAN_BEFORE_BIRTH,  //!< a span starts before the birth date
    SPANS_NOT_ORDERED,  //!< a span starts before the previous one ends
};

Check CheckPerson(const Person& p);

/** The first month in which the person is 18 or over on the first day. */
MonthIndex FirstMonthAtSpendAge(const Date& birth);

/** True when the person is 18 or over on the first day of month m. */
bool IsAtSpendAge(const Date& birth, MonthIndex m);

struct Payment {
    bool due{false};
    Units amount{0};
    bool locked{false};
};

/** The payment of one month for one person. The person must pass CheckPerson. */
Payment PaymentFor(const Person& p, MonthIndex m);

/** Number of release days up to and including month m: 0 to RELEASE_PARTS. */
int ReleaseDaysElapsed(const Date& birth, MonthIndex m);

/** Released part of a locked total after n release days (rule R7). */
Units ReleasedAfter(Units locked_total, int release_days);

/** Everything paid to one person up to and including the first day of a month. */
struct Statement {
    std::string currency;
    int payments_locked{0};      //!< payments received under 18
    int payments_spendable{0};   //!< payments received from 18 on
    Units paid_locked{0};        //!< sum of the payments received under 18
    Units paid_spendable{0};     //!< sum of the payments received from 18 on
    Units released{0};           //!< part of paid_locked released so far
    Units still_locked{0};       //!< paid_locked - released
    Units spendable{0};          //!< paid_spendable + released (before any spending)
    Units total_issued{0};       //!< paid_locked + paid_spendable
};

/** The person must pass CheckPerson. */
Statement StatementAt(const Person& p, MonthIndex through);

/** One month for everybody: the loop of the article. */
struct Credit {
    size_t person{0}; //!< position in the list given to RunMonth
    Units amount{0};
    bool locked{false};
};

struct MonthRun {
    std::vector<Credit> credits;              //!< in list order
    std::map<std::string, Units> new_coins;   //!< coins created, per birth currency
    std::vector<size_t> rejected;             //!< persons that fail CheckPerson: no payment
};

MonthRun RunMonth(const std::vector<Person>& people, MonthIndex m);

} // namespace OBasicIncome

#endif // BITCOIN_O_BASIC_INCOME_ACCRUAL_H
