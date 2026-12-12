// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Basic income, part 2: the record of a life and its events
// (o_basic_income/life_record.h). No node, no chain, no fixture.
// Times in the comments are UTC; the numbers come from Python's datetime.

#include <o_basic_income/life_record.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <string>
#include <vector>

using namespace OBasicIncome;

namespace {

constexpr int64_t DAY{86400};
constexpr int64_t T_2026_12_12{1797033600}; // 12 December 2026 00:00:00
constexpr int64_t T_2027_01_01{1798761600}; //  1 January 2027 00:00:00
constexpr int64_t T_2027_02_01{T_2027_01_01 + 31 * DAY};
constexpr int64_t T_2027_03_01{T_2027_02_01 + 28 * DAY};
constexpr int64_t T_2027_12_12{T_2026_12_12 + 365 * DAY};
constexpr int64_t T_2028_01_01{T_2027_01_01 + 365 * DAY};

LifeRecord Record(int birth_year, int birth_month, int birth_day, const std::string& currency = "OUSD")
{
    LifeRecord r;
    r.first_month = FirstMonthOf(Date{birth_year, birth_month, birth_day});
    r.birth_currency = currency;
    return r;
}

bool SamePayment(const Payment& a, const Payment& b)
{
    return a.due == b.due && a.amount == b.amount && a.locked == b.locked;
}

bool SameStatement(const Statement& a, const Statement& b)
{
    return a.currency == b.currency && a.payments_locked == b.payments_locked &&
           a.payments_spendable == b.payments_spendable && a.paid_locked == b.paid_locked &&
           a.paid_spendable == b.paid_spendable && a.released == b.released &&
           a.still_locked == b.still_locked && a.spendable == b.spendable && a.total_issued == b.total_issued;
}

} // namespace

BOOST_AUTO_TEST_SUITE(o_basic_income_life_tests)

BOOST_AUTO_TEST_CASE(first_month)
{
    BOOST_CHECK_EQUAL(FirstMonthOf({2000, 1, 15}), MonthOf(2000, 2));
    BOOST_CHECK_EQUAL(FirstMonthOf({2000, 1, 1}), MonthOf(2000, 1));
    BOOST_CHECK_EQUAL(FirstMonthOf({2000, 1, 2}), MonthOf(2000, 2));
    BOOST_CHECK_EQUAL(FirstMonthOf({2000, 12, 31}), MonthOf(2001, 1));
    BOOST_CHECK_EQUAL(FirstMonthOf({2004, 2, 29}), MonthOf(2004, 3));
    // The month of the first payment at 700 O is 216 months later, whatever the day.
    for (int day = 1; day <= 31; ++day) {
        const Date birth{2000, 1, day};
        BOOST_CHECK_EQUAL(FirstMonthAtSpendAge(birth), FirstMonthOf(birth) + 216);
    }
    BOOST_CHECK_EQUAL(MIN_MONTH, MonthOf(1900, 1));
    BOOST_CHECK_EQUAL(MAX_MONTH, MonthOf(9999, 12));
}

BOOST_AUTO_TEST_CASE(time_of_first_day)
{
    BOOST_CHECK_EQUAL(TimeOfFirstDay(MonthOf(1970, 1)), 0);
    BOOST_CHECK_EQUAL(TimeOfFirstDay(MonthOf(1900, 1)), -2208988800);
    BOOST_CHECK_EQUAL(TimeOfFirstDay(MonthOf(2000, 3)), 951868800);
    BOOST_CHECK_EQUAL(TimeOfFirstDay(MonthOf(2027, 1)), T_2027_01_01);
    BOOST_CHECK_EQUAL(TimeOfFirstDay(MonthOf(2027, 2)), T_2027_02_01);
    BOOST_CHECK_EQUAL(TimeOfFirstDay(MonthOf(2027, 3)), T_2027_03_01);
    BOOST_CHECK_EQUAL(TimeOfFirstDay(MonthOf(9999, 12)), 253399622400);
    BOOST_CHECK_EQUAL(MAX_TIME, 253402214400); // 9999-12-31 00:00:00
    // Every month from 1900 to 9999 round-trips through the date of that time.
    for (MonthIndex m = MIN_MONTH; m <= MAX_MONTH; ++m) {
        BOOST_REQUIRE(DateOfUnixTime(TimeOfFirstDay(m)) == FirstDayOf(m));
        BOOST_REQUIRE(DateOfUnixTime(TimeOfFirstDay(m) - 1).day >= 28);
    }
}

BOOST_AUTO_TEST_CASE(a_registration_and_its_first_payments)
{
    // Born 10 June 1990. The verification is accepted on 12 December 2026 at
    // 00:00:00 and runs for one year.
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, T_2027_12_12) == Applied::OK);
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    BOOST_REQUIRE_EQUAL(r.verified.size(), 1U);
    BOOST_CHECK((r.verified[0] == TimeSpan{T_2026_12_12, T_2027_12_12}));
    BOOST_CHECK_EQUAL(r.last_event, T_2026_12_12);

    BOOST_CHECK(!PaymentFor(r, MonthOf(2026, 12)).due); // 1 December: not yet verified
    BOOST_CHECK(SamePayment(PaymentFor(r, MonthOf(2027, 1)), {true, 70000, false}));
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 12)).due);  // 1 December 2027: still inside
    BOOST_CHECK(!PaymentFor(r, MonthOf(2028, 1)).due);  // expired on 12 December 2027

    // January to December 2027: 12 payments of 700 O.
    const Statement s{StatementAt(ToPerson(r), MonthOf(2030, 1))};
    BOOST_CHECK_EQUAL(s.payments_spendable, 12);
    BOOST_CHECK_EQUAL(s.total_issued, 840000);
}

BOOST_AUTO_TEST_CASE(a_period_edge_is_exact_to_the_second)
{
    // Accepted one second after midnight on 1 January 2027: that day is not paid.
    LifeRecord late{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(late, T_2027_01_01 + 1, MAX_TIME) == Applied::OK);
    BOOST_CHECK(!PaymentFor(late, MonthOf(2027, 1)).due);
    BOOST_CHECK(PaymentFor(late, MonthOf(2027, 2)).due);
    BOOST_CHECK(!PaymentFor(ToPerson(late), MonthOf(2027, 1)).due);
    BOOST_CHECK(PaymentFor(ToPerson(late), MonthOf(2027, 2)).due);

    // Accepted at midnight exactly: paid.
    LifeRecord on_time{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(on_time, T_2027_01_01, MAX_TIME) == Applied::OK);
    BOOST_CHECK(PaymentFor(on_time, MonthOf(2027, 1)).due);
    BOOST_CHECK(PaymentFor(ToPerson(on_time), MonthOf(2027, 1)).due);

    // A period that ends at midnight exactly does not cover that midnight;
    // one that ends a second later does.
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, T_2027_02_01) == Applied::OK);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 1)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 2)).due);
    BOOST_CHECK(!PaymentFor(ToPerson(r), MonthOf(2027, 2)).due);
    LifeRecord r2{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r2, T_2026_12_12, T_2027_02_01 + 1) == Applied::OK);
    BOOST_CHECK(PaymentFor(r2, MonthOf(2027, 2)).due);
    BOOST_CHECK(PaymentFor(ToPerson(r2), MonthOf(2027, 2)).due);
}

BOOST_AUTO_TEST_CASE(renewal_before_the_end_extends_the_period)
{
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, T_2027_12_12) == Applied::OK);
    // Renewed on 1 March 2027 until 1 March 2028 (T_2028_01_01 + 60 days).
    const int64_t new_end{T_2028_01_01 + 60 * DAY};
    BOOST_CHECK(ApplyVerified(r, T_2027_03_01, new_end) == Applied::OK);
    BOOST_REQUIRE_EQUAL(r.verified.size(), 1U);
    BOOST_CHECK((r.verified[0] == TimeSpan{T_2026_12_12, new_end}));
    BOOST_CHECK(PaymentFor(r, MonthOf(2028, 1)).due);

    // A renewal with an earlier end does not shorten the period.
    BOOST_CHECK(ApplyVerified(r, T_2027_03_01 + DAY, T_2027_12_12) == Applied::OK);
    BOOST_CHECK_EQUAL(r.verified[0].until, new_end);
    BOOST_CHECK_EQUAL(r.last_event, T_2027_03_01 + DAY);

    // Renewed at the very second the period ends: one period, no gap.
    BOOST_CHECK(ApplyVerified(r, new_end, new_end + 365 * DAY) == Applied::OK);
    BOOST_REQUIRE_EQUAL(r.verified.size(), 1U);
    BOOST_CHECK_EQUAL(r.verified[0].until, new_end + 365 * DAY);
}

BOOST_AUTO_TEST_CASE(renewal_after_the_end_leaves_a_gap_that_is_not_paid)
{
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, T_2027_02_01 - 10 * DAY) == Applied::OK); // ends 22 January 2027
    // Verified again on 2 March 2027.
    BOOST_CHECK(ApplyVerified(r, T_2027_03_01 + DAY, MAX_TIME) == Applied::OK);
    BOOST_REQUIRE_EQUAL(r.verified.size(), 2U);
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 1)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 2)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 3)).due);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 4)).due);
    // January, then April to December 2027 = 10 payments.
    BOOST_CHECK_EQUAL(StatementAt(ToPerson(r), MonthOf(2027, 12)).payments_spendable, 10);
}

BOOST_AUTO_TEST_CASE(an_end_event_stops_the_payments)
{
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, MAX_TIME) == Applied::OK);
    // The end is accepted on 15 February 2027.
    const int64_t end{T_2027_02_01 + 14 * DAY};
    BOOST_CHECK(ApplyEnded(r, end) == Applied::OK);
    BOOST_REQUIRE_EQUAL(r.verified.size(), 1U);
    BOOST_CHECK((r.verified[0] == TimeSpan{T_2026_12_12, end}));
    BOOST_CHECK_EQUAL(r.last_event, end);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 2)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 3)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2050, 1)).due);
    BOOST_CHECK_EQUAL(StatementAt(ToPerson(r), MonthOf(2050, 1)).payments_spendable, 2);

    // A second end has nothing to end.
    const LifeRecord before{r};
    BOOST_CHECK(ApplyEnded(r, end + DAY) == Applied::NOT_VERIFIED);
    BOOST_CHECK(r == before);

    // An end that is not a death is not final: a later verification opens a new period.
    BOOST_CHECK(!r.deceased);
    BOOST_CHECK(ApplyVerified(r, end + 30 * DAY, MAX_TIME) == Applied::OK);
    BOOST_CHECK_EQUAL(r.verified.size(), 2U);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 3)).due);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 4)).due);
}

BOOST_AUTO_TEST_CASE(a_death_is_final)
{
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, MAX_TIME) == Applied::OK);
    // The death is accepted on 15 February 2027.
    const int64_t death{T_2027_02_01 + 14 * DAY};
    BOOST_CHECK(ApplyDeath(r, death) == Applied::OK);
    BOOST_CHECK(r.deceased);
    BOOST_REQUIRE_EQUAL(r.verified.size(), 1U);
    BOOST_CHECK((r.verified[0] == TimeSpan{T_2026_12_12, death}));
    BOOST_CHECK_EQUAL(r.last_event, death);
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 2)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 3)).due);

    // No event is accepted after it, whatever its time, and the record does not move.
    const LifeRecord after_death{r};
    BOOST_CHECK(ApplyVerified(r, death + 30 * DAY, MAX_TIME) == Applied::DECEASED);
    BOOST_CHECK(ApplyVerified(r, death, MAX_TIME) == Applied::DECEASED);
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01, MAX_TIME) == Applied::DECEASED);
    BOOST_CHECK(ApplyEnded(r, death + DAY) == Applied::DECEASED);
    BOOST_CHECK(ApplyEnded(r, T_2027_01_01) == Applied::DECEASED);
    BOOST_CHECK(ApplyDeath(r, death + DAY) == Applied::DECEASED);
    BOOST_CHECK(ApplyDeath(r, death) == Applied::DECEASED);
    BOOST_CHECK(r == after_death);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 4)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2060, 1)).due);
    // January and February 2027: two payments of 700 O, for ever.
    BOOST_CHECK_EQUAL(StatementAt(ToPerson(r), MonthOf(2060, 1)).total_issued, 140000);
}

BOOST_AUTO_TEST_CASE(a_death_recorded_while_no_period_is_open)
{
    // Verified until 22 January 2027, lapsed, death accepted on 1 March 2027.
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, T_2027_02_01 - 10 * DAY) == Applied::OK);
    BOOST_CHECK(ApplyDeath(r, T_2027_03_01) == Applied::OK);
    BOOST_CHECK(r.deceased);
    BOOST_REQUIRE_EQUAL(r.verified.size(), 1U);
    BOOST_CHECK_EQUAL(r.verified[0].until, T_2027_02_01 - 10 * DAY); // the past period is untouched
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    BOOST_CHECK(ApplyVerified(r, T_2027_03_01 + DAY, MAX_TIME) == Applied::DECEASED);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 4)).due);

    // A death on a record that was never verified: accepted, and final too.
    LifeRecord never{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyDeath(never, T_2027_01_01) == Applied::OK);
    BOOST_CHECK(never.verified.empty());
    BOOST_CHECK(CheckRecord(never) == RecordCheck::OK);
    BOOST_CHECK(ApplyVerified(never, T_2027_02_01, MAX_TIME) == Applied::DECEASED);
}

BOOST_AUTO_TEST_CASE(a_death_cannot_reach_into_the_past)
{
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, MAX_TIME) == Applied::OK);
    BOOST_CHECK(ApplyVerified(r, T_2027_03_01, MAX_TIME) == Applied::OK); // last event: 1 March 2027
    const LifeRecord before{r};
    BOOST_CHECK(ApplyDeath(r, T_2027_01_01) == Applied::OUT_OF_ORDER);
    BOOST_CHECK(ApplyDeath(r, -1) == Applied::BAD_TIME);
    BOOST_CHECK(ApplyDeath(r, MAX_TIME + 1) == Applied::BAD_TIME);
    BOOST_CHECK(r == before);
    BOOST_CHECK(!r.deceased);
    // At the time of the last event itself: accepted. 1 March is then not paid.
    BOOST_CHECK(ApplyDeath(r, T_2027_03_01) == Applied::OK);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 2)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 3)).due);

    // A death at the second the only period started leaves no period.
    LifeRecord r2{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r2, T_2027_01_01, MAX_TIME) == Applied::OK);
    BOOST_CHECK(ApplyDeath(r2, T_2027_01_01) == Applied::OK);
    BOOST_CHECK(r2.verified.empty());
    BOOST_CHECK(r2.deceased);
    BOOST_CHECK(CheckRecord(r2) == RecordCheck::OK);
}

BOOST_AUTO_TEST_CASE(an_end_cannot_reach_into_the_past)
{
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2026_12_12, MAX_TIME) == Applied::OK);
    BOOST_CHECK(ApplyVerified(r, T_2027_03_01, MAX_TIME) == Applied::OK); // last event: 1 March 2027
    const LifeRecord before{r};
    BOOST_CHECK(ApplyEnded(r, T_2027_01_01) == Applied::OUT_OF_ORDER);
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01, MAX_TIME) == Applied::OUT_OF_ORDER);
    BOOST_CHECK(r == before);
    // At the time of the last event itself: accepted.
    BOOST_CHECK(ApplyEnded(r, T_2027_03_01) == Applied::OK);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 2)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 3)).due);
}

BOOST_AUTO_TEST_CASE(ended_at_the_second_it_started)
{
    LifeRecord r{Record(1990, 6, 10)};
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01, MAX_TIME) == Applied::OK);
    BOOST_CHECK(ApplyEnded(r, T_2027_01_01) == Applied::OK);
    BOOST_CHECK(r.verified.empty());
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 1)).due);
}

BOOST_AUTO_TEST_CASE(refused_events_change_nothing)
{
    LifeRecord r{Record(1990, 6, 10)};
    const LifeRecord empty{r};
    BOOST_CHECK(ApplyEnded(r, T_2027_01_01) == Applied::NOT_VERIFIED);
    BOOST_CHECK(ApplyVerified(r, -1, T_2027_01_01) == Applied::BAD_TIME);
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01, MAX_TIME + 1) == Applied::BAD_TIME);
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01, T_2027_01_01) == Applied::BAD_PERIOD);
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01, T_2027_01_01 - 1) == Applied::BAD_PERIOD);
    BOOST_CHECK(ApplyEnded(r, -1) == Applied::BAD_TIME);
    BOOST_CHECK(ApplyEnded(r, MAX_TIME + 1) == Applied::BAD_TIME);
    BOOST_CHECK(r == empty);
    // The shortest period: one second.
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01, T_2027_01_01 + 1) == Applied::OK);
    BOOST_CHECK(PaymentFor(r, MonthOf(2027, 1)).due);
    BOOST_CHECK(PaymentFor(ToPerson(r), MonthOf(2027, 1)).due);
    // Once the period is over, an end has nothing to end.
    BOOST_CHECK(ApplyEnded(r, T_2027_01_01 + 1) == Applied::NOT_VERIFIED);
}

BOOST_AUTO_TEST_CASE(record_checks)
{
    LifeRecord r{Record(1990, 6, 10)};
    r.first_month = MIN_MONTH - 1;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_FIRST_MONTH);
    r.first_month = MAX_MONTH + 1;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_FIRST_MONTH);
    r.first_month = MAX_MONTH;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    r.first_month = MIN_MONTH;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    r.birth_currency.clear();
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_CURRENCY);

    r = Record(1990, 6, 10);
    r.verified = {{10, 10}};
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_SPAN);
    r.verified = {{-1, 10}};
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_SPAN);
    r.verified = {{10, MAX_TIME + 1}};
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_SPAN);
    r.verified = {{10, 20}, {19, 30}};
    r.last_event = 19;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::SPANS_NOT_ORDERED);
    r.verified = {{10, 20}, {20, 30}};
    r.last_event = 20;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    r.last_event = 19;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_LAST_EVENT);
    r.last_event = MAX_TIME + 1;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_LAST_EVENT);
    r.last_event = -1;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_LAST_EVENT);

    // A record marked deceased may not hold a period that runs past the death.
    r.verified = {{10, 20}, {20, 30}};
    r.last_event = 25;
    r.deceased = true;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::BAD_DEATH);
    r.last_event = 30;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
    r.last_event = 40;
    BOOST_CHECK(CheckRecord(r) == RecordCheck::OK);
}

BOOST_AUTO_TEST_CASE(a_child_registered_at_birth)
{
    // Born 15 January 2027, verification accepted on 20 January 2027, no end.
    LifeRecord r{Record(2027, 1, 15, "OMXN")};
    BOOST_CHECK_EQUAL(r.first_month, MonthOf(2027, 2));
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01 + 19 * DAY, MAX_TIME) == Applied::OK);
    BOOST_CHECK(SamePayment(PaymentFor(r, MonthOf(2027, 2)), {true, 42000, true}));
    BOOST_CHECK(SamePayment(PaymentFor(r, MonthOf(2045, 1)), {true, 42000, true}));
    BOOST_CHECK(SamePayment(PaymentFor(r, MonthOf(2045, 2)), {true, 70000, false}));
    const Person p{ToPerson(r)};
    BOOST_CHECK(CheckPerson(p) == Check::OK);
    BOOST_CHECK_EQUAL(p.birth_currency, "OMXN");
    BOOST_CHECK((p.birth == Date{2027, 2, 1}));
    // The period started before the first month: it is read from the first month on.
    BOOST_REQUIRE_EQUAL(p.verified.size(), 1U);
    BOOST_CHECK((p.verified[0].from == Date{2027, 2, 1}));
    const Statement s{StatementAt(p, MonthOf(2045, 1))};
    BOOST_CHECK_EQUAL(s.payments_locked, 216);
    BOOST_CHECK_EQUAL(s.paid_locked, 9072000);
}

BOOST_AUTO_TEST_CASE(a_period_before_the_first_month_or_inside_one_day_gives_no_payment)
{
    LifeRecord r{Record(2027, 1, 15)};
    // 3 January 2027 10:00 to 3 January 2027 11:00: holds no midnight.
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01 + 2 * DAY + 36000, T_2027_01_01 + 2 * DAY + 39600) == Applied::OK);
    // 10 to 20 January 2027: before the first month (February).
    BOOST_CHECK(ApplyVerified(r, T_2027_01_01 + 9 * DAY, T_2027_01_01 + 19 * DAY) == Applied::OK);
    BOOST_CHECK_EQUAL(r.verified.size(), 2U);
    const Person p{ToPerson(r)};
    BOOST_CHECK(CheckPerson(p) == Check::OK);
    BOOST_CHECK(p.verified.empty());
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2060, 1)).total_issued, 0);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 1)).due);
    BOOST_CHECK(!PaymentFor(r, MonthOf(2027, 2)).due);

    // A period that opens before the first month (12 December 2026, a month
    // before the birth) pays nothing until the first month.
    LifeRecord early{Record(2027, 1, 15)};
    BOOST_CHECK(ApplyVerified(early, T_2026_12_12, MAX_TIME) == Applied::OK);
    BOOST_CHECK(!PaymentFor(early, MonthOf(2027, 1)).due);
    BOOST_CHECK(PaymentFor(early, MonthOf(2027, 2)).due);
    BOOST_CHECK(!PaymentFor(ToPerson(early), MonthOf(2027, 1)).due);
    BOOST_CHECK(PaymentFor(ToPerson(early), MonthOf(2027, 2)).due);
}

BOOST_AUTO_TEST_CASE(the_first_month_is_all_the_arithmetic_needs_of_a_birth_date)
{
    // For every birth day of 2000 and 2001: a person described by the full
    // birth date and one described by the first month alone are paid alike,
    // month after month, with periods that start, lapse and end.
    for (int year : {2000, 2001}) {
        for (int month = 1; month <= 12; ++month) {
            for (int day = 1; day <= 31; ++day) {
                const Date birth{year, month, day};
                if (!IsValidDate(birth)) continue;
                Person full;
                full.birth = birth;
                full.birth_currency = "OEUR";
                // Verified from the day after birth to 5 May 2010, again from
                // 1 July 2012 to 1 January 2031.
                const Date day_after{DateOfUnixTime(TimeOfFirstDay(MonthOf(birth)) + int64_t{birth.day} * DAY)};
                full.verified = {{day_after, {2010, 5, 5}}, {{2012, 7, 1}, {2031, 1, 1}}};
                BOOST_REQUIRE(CheckPerson(full) == Check::OK);

                LifeRecord r;
                r.first_month = FirstMonthOf(birth);
                r.birth_currency = "OEUR";
                const int64_t t_after{TimeOfFirstDay(MonthOf(birth)) + int64_t{birth.day} * DAY};
                BOOST_REQUIRE(ApplyVerified(r, t_after, TimeOfFirstDay(MonthOf(2010, 5)) + 4 * DAY) == Applied::OK);
                BOOST_REQUIRE(ApplyVerified(r, TimeOfFirstDay(MonthOf(2012, 7)), MAX_TIME) == Applied::OK);
                BOOST_REQUIRE(ApplyEnded(r, TimeOfFirstDay(MonthOf(2031, 1))) == Applied::OK);
                BOOST_REQUIRE(CheckRecord(r) == RecordCheck::OK);
                const Person from_record{ToPerson(r)};
                BOOST_REQUIRE(CheckPerson(from_record) == Check::OK);

                for (MonthIndex m = MonthOf(birth) - 2; m <= MonthOf(2045, 12); ++m) {
                    const Payment a{PaymentFor(full, m)};
                    BOOST_REQUIRE(SamePayment(a, PaymentFor(r, m)));
                    BOOST_REQUIRE(SamePayment(a, PaymentFor(from_record, m)));
                    BOOST_REQUIRE(ReleaseDaysElapsed(full.birth, m) == ReleaseDaysElapsed(from_record.birth, m));
                }
                for (MonthIndex m : {MonthOf(2010, 6), MonthOf(2018, 3), MonthOf(2030, 12), MonthOf(2045, 12)}) {
                    BOOST_REQUIRE(SameStatement(StatementAt(full, m), StatementAt(from_record, m)));
                }
            }
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()
