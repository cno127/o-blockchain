// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Basic income, part 1: what a person is owed (o_basic_income/accrual.h).
// No node, no chain, no fixture: plain arithmetic on dates and whole numbers.
// Every expected figure below is worked out by hand in the comment beside it.

#include <o_basic_income/accrual.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <string>
#include <vector>

using namespace OBasicIncome;

namespace {

const Date FOREVER{9999, 12, 31};

Person Born(int y, int m, int d, const std::string& currency = "OUSD")
{
    Person p;
    p.birth = Date{y, m, d};
    p.birth_currency = currency;
    p.verified = {{p.birth, FOREVER}};
    return p;
}

/** Age in whole years on a day, written a second way: by comparing birthdays.
 *  feb29_on_mar1 picks the reading of a 29 February birthday in a common year. */
int AgeOn(const Date& birth, const Date& day, bool feb29_on_mar1)
{
    int bm = birth.month, bd = birth.day;
    const bool leap = (day.year % 4 == 0 && day.year % 100 != 0) || day.year % 400 == 0;
    if (bm == 2 && bd == 29 && !leap) {
        if (feb29_on_mar1) { bm = 3; bd = 1; } else { bd = 28; }
    }
    int age = day.year - birth.year;
    if (day.month < bm || (day.month == bm && day.day < bd)) --age;
    return age;
}

} // namespace

BOOST_AUTO_TEST_SUITE(o_basic_income_tests)

BOOST_AUTO_TEST_CASE(constants)
{
    BOOST_CHECK_EQUAL(UNITS_PER_O, 100);
    BOOST_CHECK_EQUAL(MONTHLY_UNDER_SPEND_AGE, 42000); // 420 O = 7 x 60 meals
    BOOST_CHECK_EQUAL(MONTHLY_FROM_SPEND_AGE, 70000);  // 700 O
    BOOST_CHECK_EQUAL(RELEASE_PARTS, 264);             // 22 years x 12 months
}

BOOST_AUTO_TEST_CASE(dates)
{
    BOOST_CHECK(IsValidDate({2000, 2, 29}));
    BOOST_CHECK(!IsValidDate({1900, 2, 29})); // 1900 is not a leap year
    BOOST_CHECK(!IsValidDate({2001, 2, 29}));
    BOOST_CHECK(!IsValidDate({2001, 4, 31}));
    BOOST_CHECK(!IsValidDate({2001, 13, 1}));
    BOOST_CHECK(!IsValidDate({2001, 0, 1}));
    BOOST_CHECK(!IsValidDate({2001, 1, 0}));
    BOOST_CHECK(!IsValidDate({1899, 12, 31}));
    BOOST_CHECK(!IsValidDate({10000, 1, 1}));

    BOOST_CHECK(Before({2000, 1, 31}, {2000, 2, 1}));
    BOOST_CHECK(Before({1999, 12, 31}, {2000, 1, 1}));
    BOOST_CHECK(!Before({2000, 2, 1}, {2000, 2, 1}));
    BOOST_CHECK(!Before({2000, 2, 2}, {2000, 2, 1}));

    BOOST_CHECK_EQUAL(MonthOf(2000, 1), 24000);
    BOOST_CHECK_EQUAL(MonthOf(Date{2000, 12, 31}), 24011);
    BOOST_CHECK((FirstDayOf(24011) == Date{2000, 12, 1}));
    BOOST_CHECK((FirstDayOf(24012) == Date{2001, 1, 1}));

    // Reference values from Python's datetime.
    BOOST_CHECK((DateOfUnixTime(0) == Date{1970, 1, 1}));
    BOOST_CHECK((DateOfUnixTime(-1) == Date{1969, 12, 31}));
    BOOST_CHECK((DateOfUnixTime(86399) == Date{1970, 1, 1}));
    BOOST_CHECK((DateOfUnixTime(86400) == Date{1970, 1, 2}));
    BOOST_CHECK((DateOfUnixTime(951782400) == Date{2000, 2, 29}));
    BOOST_CHECK((DateOfUnixTime(1798761599) == Date{2026, 12, 31}));
    BOOST_CHECK((DateOfUnixTime(1798761600) == Date{2027, 1, 1}));
    BOOST_CHECK((DateOfUnixTime(4102444799) == Date{2099, 12, 31}));
    BOOST_CHECK((DateOfUnixTime(253402300799) == Date{9999, 12, 31}));
}

BOOST_AUTO_TEST_CASE(a_life_from_birth)
{
    // Born 15 January 2000, registered five days later, verified ever since.
    Person p{Born(2000, 1, 15)};
    p.verified = {{{2000, 1, 20}, FOREVER}};
    BOOST_CHECK(CheckPerson(p) == Check::OK);

    // 1 January 2000 is before the birth: nothing.
    BOOST_CHECK(!PaymentFor(p, MonthOf(2000, 1)).due);

    // 1 February 2000: first payment, 420 O, locked.
    Payment first{PaymentFor(p, MonthOf(2000, 2))};
    BOOST_CHECK(first.due);
    BOOST_CHECK_EQUAL(first.amount, 42000);
    BOOST_CHECK(first.locked);

    // 18 on 15 January 2018. 1 January 2018: still 17. 1 February 2018: 18.
    Payment last_minor{PaymentFor(p, MonthOf(2018, 1))};
    BOOST_CHECK(last_minor.due && last_minor.locked);
    BOOST_CHECK_EQUAL(last_minor.amount, 42000);
    Payment first_adult{PaymentFor(p, MonthOf(2018, 2))};
    BOOST_CHECK(first_adult.due && !first_adult.locked);
    BOOST_CHECK_EQUAL(first_adult.amount, 70000);

    // February 2000 to January 2018 = 216 payments of 420 O = 90,720 O locked.
    Statement at17{StatementAt(p, MonthOf(2018, 1))};
    BOOST_CHECK_EQUAL(at17.currency, "OUSD");
    BOOST_CHECK_EQUAL(at17.payments_locked, 216);
    BOOST_CHECK_EQUAL(at17.payments_spendable, 0);
    BOOST_CHECK_EQUAL(at17.paid_locked, 9072000);
    BOOST_CHECK_EQUAL(at17.released, 0);
    BOOST_CHECK_EQUAL(at17.still_locked, 9072000);
    BOOST_CHECK_EQUAL(at17.spendable, 0);

    // 1 February 2018: one payment of 700 O and release 1 of 264:
    // floor(9,072,000 / 264) = 34,363 units (343.63 O).
    Statement at18{StatementAt(p, MonthOf(2018, 2))};
    BOOST_CHECK_EQUAL(at18.payments_spendable, 1);
    BOOST_CHECK_EQUAL(at18.released, 34363);
    BOOST_CHECK_EQUAL(at18.still_locked, 9072000 - 34363);
    BOOST_CHECK_EQUAL(at18.spendable, 70000 + 34363);
    BOOST_CHECK_EQUAL(at18.total_issued, 9072000 + 70000);

    // 1 December 2039: release 263 of 264: floor(9,072,000 x 263 / 264) = 9,037,636.
    Statement at39{StatementAt(p, MonthOf(2039, 12))};
    BOOST_CHECK_EQUAL(at39.released, 9037636);
    BOOST_CHECK_EQUAL(at39.still_locked, 34364);

    // 1 January 2040: release 264 of 264, the person turns 40 two weeks later.
    Statement at40{StatementAt(p, MonthOf(2040, 1))};
    BOOST_CHECK_EQUAL(at40.released, 9072000);
    BOOST_CHECK_EQUAL(at40.still_locked, 0);
    BOOST_CHECK_EQUAL(at40.payments_spendable, 264); // February 2018 to January 2040
    BOOST_CHECK_EQUAL(at40.spendable, 264 * 70000 + 9072000);

    // Nothing more is released later.
    Statement at60{StatementAt(p, MonthOf(2060, 1))};
    BOOST_CHECK_EQUAL(at60.released, 9072000);
    BOOST_CHECK_EQUAL(at60.payments_spendable, 264 + 240);
}

BOOST_AUTO_TEST_CASE(born_on_the_first_day_of_a_month)
{
    // Born 1 March 2000: 1 March 2000 is not before the birth, so it is paid.
    Person p{Born(2000, 3, 1)};
    BOOST_CHECK(PaymentFor(p, MonthOf(2000, 3)).due);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2000, 2)).due);
    // 18 on 1 March 2018: that day's payment is the first one at 700 O.
    BOOST_CHECK(PaymentFor(p, MonthOf(2018, 2)).locked);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2018, 3)).locked);
    BOOST_CHECK_EQUAL(PaymentFor(p, MonthOf(2018, 3)).amount, 70000);
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2018, 2)).payments_locked, 216);
    // Last release on 1 February 2040, 40 on 1 March 2040.
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2040, 1)).still_locked, 34364);
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2040, 2)).still_locked, 0);
}

BOOST_AUTO_TEST_CASE(born_on_29_february)
{
    Person p{Born(2004, 2, 29)};
    BOOST_CHECK_EQUAL(FirstMonthAtSpendAge(p.birth), MonthOf(2022, 3));
    BOOST_CHECK(PaymentFor(p, MonthOf(2022, 2)).locked);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2022, 3)).locked);
}

BOOST_AUTO_TEST_CASE(spend_age_agrees_with_a_birthday_comparison)
{
    // Every birth day of 2000 (leap) and 2001, every first day of a month for
    // 45 years: the month rule must agree with an age computed from birthdays,
    // under both readings of a 29 February birthday.
    for (int year : {2000, 2001}) {
        for (int month = 1; month <= 12; ++month) {
            for (int day = 1; day <= 31; ++day) {
                const Date birth{year, month, day};
                if (!IsValidDate(birth)) continue;
                for (MonthIndex m = MonthOf(birth); m < MonthOf(birth) + 45 * 12; ++m) {
                    const Date first{FirstDayOf(m)};
                    const bool expected{AgeOn(birth, first, true) >= 18};
                    BOOST_REQUIRE(expected == (AgeOn(birth, first, false) >= 18));
                    BOOST_REQUIRE(IsAtSpendAge(birth, m) == expected);
                    // Release days: one per month while the age is 18 to 39.
                    const int age{AgeOn(birth, first, true)};
                    const int before{m > MonthOf(birth) ? ReleaseDaysElapsed(birth, m - 1) : 0};
                    const int now{ReleaseDaysElapsed(birth, m)};
                    BOOST_REQUIRE((now - before) == ((age >= 18 && age < 40) ? 1 : 0));
                }
                BOOST_REQUIRE(ReleaseDaysElapsed(birth, MonthOf(birth) + 45 * 12) == RELEASE_PARTS);
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(release_in_equal_parts)
{
    // For several locked totals: the parts add up to the total exactly, never
    // go down, and differ from each other by at most one unit.
    for (Units total : {Units{0}, Units{1}, Units{263}, Units{264}, Units{265}, Units{42000},
                        Units{4032000}, Units{9072000}, Units{9072001}}) {
        BOOST_CHECK_EQUAL(ReleasedAfter(total, 0), 0);
        BOOST_CHECK_EQUAL(ReleasedAfter(total, -5), 0);
        BOOST_CHECK_EQUAL(ReleasedAfter(total, RELEASE_PARTS), total);
        BOOST_CHECK_EQUAL(ReleasedAfter(total, RELEASE_PARTS + 100), total);
        const Units small_part{total / RELEASE_PARTS};
        Units sum{0};
        for (int n = 1; n <= RELEASE_PARTS; ++n) {
            const Units part{ReleasedAfter(total, n) - ReleasedAfter(total, n - 1)};
            BOOST_REQUIRE(part == small_part || part == small_part + 1);
            sum += part;
        }
        BOOST_CHECK_EQUAL(sum, total);
    }
    // 9,072,000 units in 264 parts: 34,363.63..., so parts of 34,363 or 34,364.
    BOOST_CHECK_EQUAL(ReleasedAfter(9072000, 1), 34363);
    BOOST_CHECK_EQUAL(ReleasedAfter(9072000, 2), 68727);
    BOOST_CHECK_EQUAL(ReleasedAfter(9072000, 132), 4536000); // half way, half out
}

BOOST_AUTO_TEST_CASE(registered_as_an_adult_no_back_payment)
{
    // Born 10 June 1990, verified from 12 December 2026 (age 36).
    Person p{Born(1990, 6, 10)};
    p.verified = {{{2026, 12, 12}, FOREVER}};
    BOOST_CHECK(CheckPerson(p) == Check::OK);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2026, 12)).due); // 1 December: not yet verified
    Payment jan{PaymentFor(p, MonthOf(2027, 1))};
    BOOST_CHECK(jan.due && !jan.locked);
    BOOST_CHECK_EQUAL(jan.amount, 70000);
    // January to March 2027: three payments of 700 O, nothing for the 36 years before.
    Statement s{StatementAt(p, MonthOf(2027, 3))};
    BOOST_CHECK_EQUAL(s.payments_locked, 0);
    BOOST_CHECK_EQUAL(s.payments_spendable, 3);
    BOOST_CHECK_EQUAL(s.total_issued, 210000);
    BOOST_CHECK_EQUAL(s.spendable, 210000);
    BOOST_CHECK_EQUAL(s.released, 0);
}

BOOST_AUTO_TEST_CASE(registered_as_a_child)
{
    // Born 20 May 2010, verified from the 10th birthday, 20 May 2020.
    Person p{Born(2010, 5, 20)};
    p.verified = {{{2020, 5, 20}, FOREVER}};
    // June 2020 to May 2028 = 96 payments of 420 O = 40,320 O locked.
    Statement s{StatementAt(p, MonthOf(2028, 5))};
    BOOST_CHECK_EQUAL(s.payments_locked, 96);
    BOOST_CHECK_EQUAL(s.paid_locked, 4032000);
    BOOST_CHECK_EQUAL(s.released, 0);
    // 1 June 2028, age 18: floor(4,032,000 / 264) = 15,272 units.
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2028, 6)).released, 15272);
    // 100 release days: floor(4,032,000 x 100 / 264) = 1,527,272.
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2028, 6) + 99).released, 1527272);
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2050, 5)).still_locked, 0);
}

BOOST_AUTO_TEST_CASE(a_lapse_is_not_paid_back)
{
    // Verified to the end of 2004, not during 2005, again from 1 January 2006.
    Person p{Born(2000, 1, 15)};
    p.verified = {{{2000, 1, 20}, {2005, 1, 1}}, {{2006, 1, 1}, FOREVER}};
    BOOST_CHECK(CheckPerson(p) == Check::OK);
    BOOST_CHECK(PaymentFor(p, MonthOf(2004, 12)).due);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2005, 1)).due); // the span ends before that day
    BOOST_CHECK(!PaymentFor(p, MonthOf(2005, 12)).due);
    BOOST_CHECK(PaymentFor(p, MonthOf(2006, 1)).due);
    // 216 months less the 12 of 2005.
    Statement s{StatementAt(p, MonthOf(2018, 1))};
    BOOST_CHECK_EQUAL(s.payments_locked, 204);
    BOOST_CHECK_EQUAL(s.paid_locked, 204 * 42000);
}

BOOST_AUTO_TEST_CASE(payments_stop_when_verification_ends)
{
    // Verification ends on 15 July 2030 (a confirmed death, or liveness lost).
    Person p{Born(2000, 1, 15)};
    p.verified = {{{2000, 1, 20}, {2030, 7, 15}}};
    BOOST_CHECK(PaymentFor(p, MonthOf(2030, 7)).due);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2030, 8)).due);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2031, 1)).due);
    // February 2018 to July 2030 = 150 payments at 700 O, then none.
    Statement s{StatementAt(p, MonthOf(2035, 1))};
    BOOST_CHECK_EQUAL(s.payments_spendable, 150);
    BOOST_CHECK_EQUAL(s.paid_spendable, 150 * 70000);
    // Rule R8: the release schedule follows the calendar (open point).
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2040, 1)).still_locked, 0);
}

BOOST_AUTO_TEST_CASE(never_verified_never_paid)
{
    Person p{Born(2000, 1, 15)};
    p.verified.clear();
    BOOST_CHECK(CheckPerson(p) == Check::OK);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2020, 1)).due);
    BOOST_CHECK_EQUAL(StatementAt(p, MonthOf(2050, 1)).total_issued, 0);
}

BOOST_AUTO_TEST_CASE(person_checks)
{
    BOOST_CHECK(CheckPerson(Born(2000, 1, 15)) == Check::OK);
    BOOST_CHECK(CheckPerson(Born(2001, 2, 29)) == Check::BAD_BIRTH_DATE);
    BOOST_CHECK(CheckPerson(Born(2000, 1, 15, "")) == Check::BAD_CURRENCY);

    Person p{Born(2000, 1, 15)};
    p.verified = {{{2000, 1, 20}, {2000, 13, 1}}};
    BOOST_CHECK(CheckPerson(p) == Check::BAD_SPAN_DATE);
    p.verified = {{{2000, 1, 20}, {2000, 1, 20}}};
    BOOST_CHECK(CheckPerson(p) == Check::EMPTY_SPAN);
    p.verified = {{{2001, 1, 20}, {2000, 1, 20}}};
    BOOST_CHECK(CheckPerson(p) == Check::EMPTY_SPAN);
    p.verified = {{{2000, 1, 14}, FOREVER}};
    BOOST_CHECK(CheckPerson(p) == Check::SPAN_BEFORE_BIRTH);
    // Even for a record that skipped the check, nothing is paid before the birth.
    p.verified = {{{1999, 12, 1}, FOREVER}};
    BOOST_CHECK(CheckPerson(p) == Check::SPAN_BEFORE_BIRTH);
    BOOST_CHECK(!PaymentFor(p, MonthOf(2000, 1)).due);
    BOOST_CHECK(PaymentFor(p, MonthOf(2000, 2)).due);
    p.verified = {{{2000, 1, 20}, {2005, 1, 1}}, {{2004, 12, 31}, FOREVER}};
    BOOST_CHECK(CheckPerson(p) == Check::SPANS_NOT_ORDERED);
    // A span may start on the day the previous one ends.
    p.verified = {{{2000, 1, 20}, {2005, 1, 1}}, {{2005, 1, 1}, FOREVER}};
    BOOST_CHECK(CheckPerson(p) == Check::OK);
    BOOST_CHECK(PaymentFor(p, MonthOf(2005, 1)).due);
}

BOOST_AUTO_TEST_CASE(one_month_for_everybody)
{
    // 1 January 2027. Each amount stays in the person's birth currency.
    std::vector<Person> people;
    people.push_back(Born(1990, 6, 10, "OUSD")); // 36: 700 O, spendable
    people.push_back(Born(2015, 3, 3, "OMXN"));  // 11: 420 O, locked
    people.push_back(Born(1975, 8, 8, "OMXN"));  // 51: 700 O, spendable
    people.push_back(Born(2001, 2, 29, "OEUR")); // invalid birth date: rejected
    people.push_back(Born(2009, 1, 1, "OEUR"));  // 18 that very day: 700 O, spendable
    people.push_back(Born(2009, 1, 2, "OEUR"));  // 18 the next day: 420 O, locked
    people.push_back(Born(2027, 1, 2, "OVES"));  // not born yet: nothing
    Person lapsed{Born(1980, 1, 1, "OUSD")};
    lapsed.verified = {{{1980, 1, 1}, {2026, 12, 31}}}; // lapsed the day before: nothing
    people.push_back(lapsed);

    MonthRun run{RunMonth(people, MonthOf(2027, 1))};
    BOOST_REQUIRE_EQUAL(run.rejected.size(), 1U);
    BOOST_CHECK_EQUAL(run.rejected[0], 3U);
    BOOST_REQUIRE_EQUAL(run.credits.size(), 5U);
    const size_t who[5]{0, 1, 2, 4, 5};
    const Units amount[5]{70000, 42000, 70000, 70000, 42000};
    const bool locked[5]{false, true, false, false, true};
    for (int i = 0; i < 5; ++i) {
        BOOST_CHECK_EQUAL(run.credits[i].person, who[i]);
        BOOST_CHECK_EQUAL(run.credits[i].amount, amount[i]);
        BOOST_CHECK_EQUAL(run.credits[i].locked, locked[i]);
    }
    BOOST_REQUIRE_EQUAL(run.new_coins.size(), 3U);
    BOOST_CHECK_EQUAL(run.new_coins.at("OUSD"), 70000);
    BOOST_CHECK_EQUAL(run.new_coins.at("OMXN"), 112000);
    BOOST_CHECK_EQUAL(run.new_coins.at("OEUR"), 112000);
    BOOST_CHECK_EQUAL(run.new_coins.count("OVES"), 0U);
}

BOOST_AUTO_TEST_CASE(statement_equals_the_sum_of_the_monthly_runs)
{
    std::vector<Person> people;
    people.push_back(Born(2000, 1, 15));
    people.push_back(Born(2004, 2, 29, "OEUR"));
    Person gaps{Born(1999, 12, 31, "OMXN")};
    gaps.verified = {{{2003, 7, 1}, {2010, 2, 2}}, {{2017, 11, 30}, {2031, 1, 1}}};
    people.push_back(gaps);

    std::vector<Units> locked(people.size(), 0), spendable(people.size(), 0);
    Units created{0};
    for (MonthIndex m = MonthOf(1999, 1); m <= MonthOf(2045, 12); ++m) {
        MonthRun run{RunMonth(people, m)};
        for (const Credit& c : run.credits) {
            (c.locked ? locked : spendable)[c.person] += c.amount;
        }
        for (const auto& [currency, units] : run.new_coins) created += units;
    }
    Units issued{0};
    for (size_t i = 0; i < people.size(); ++i) {
        Statement s{StatementAt(people[i], MonthOf(2045, 12))};
        BOOST_CHECK_EQUAL(s.paid_locked, locked[i]);
        BOOST_CHECK_EQUAL(s.paid_spendable, spendable[i]);
        BOOST_CHECK_EQUAL(s.still_locked + s.spendable, s.total_issued);
        issued += s.total_issued;
    }
    BOOST_CHECK_EQUAL(created, issued);
    BOOST_CHECK(issued > 0);
}

BOOST_AUTO_TEST_SUITE_END()
