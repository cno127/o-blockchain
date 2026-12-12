// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Basic income, part 3: when the monthly payment runs on a chain
// (o_basic_income/schedule.h). No node, no chain, no fixture.
// Times in the comments are UTC; the numbers come from Python's datetime.

#include <o_basic_income/schedule.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

using namespace OBasicIncome;

namespace {

constexpr int64_t DAY{86400};
constexpr int64_t T_2027_01_01{1798761600}; // 1 January 2027 00:00:00
constexpr int64_t T_2027_02_01{1801440000};
constexpr int64_t T_2027_03_01{1803859200};
constexpr int64_t T_2027_04_01{1806537600};

LifeRecord Record(int birth_year, int birth_month, int birth_day, const std::string& currency = "OUSD")
{
    LifeRecord r;
    r.first_month = FirstMonthOf(Date{birth_year, birth_month, birth_day});
    r.birth_currency = currency;
    return r;
}

bool SameRun(const MonthRun& a, const MonthRun& b)
{
    if (a.credits.size() != b.credits.size() || a.new_coins != b.new_coins || a.rejected != b.rejected) return false;
    for (size_t i = 0; i < a.credits.size(); ++i) {
        if (a.credits[i].person != b.credits[i].person || a.credits[i].amount != b.credits[i].amount ||
            a.credits[i].locked != b.credits[i].locked) return false;
    }
    return true;
}

} // namespace

BOOST_AUTO_TEST_SUITE(o_basic_income_schedule_tests)

BOOST_AUTO_TEST_CASE(the_first_block_at_or_after_midnight_of_the_first)
{
    // 31 December 2026 23:59:59, then 1 January 2027 00:00:00: January runs.
    auto due{MonthsDueBetween(T_2027_01_01 - 1, T_2027_01_01)};
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK((*due == MonthsDue{MonthOf(2027, 1), 1}));

    // The block before was already at midnight: January ran there, not here.
    due = MonthsDueBetween(T_2027_01_01, T_2027_01_01 + 600);
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK_EQUAL(due->count, 0);

    // Two blocks inside December: nothing.
    due = MonthsDueBetween(T_2027_01_01 - 1200, T_2027_01_01 - 1);
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK_EQUAL(due->count, 0);

    // Midnight passed between the two blocks: January runs in the later one.
    due = MonthsDueBetween(T_2027_01_01 - 300, T_2027_01_01 + 300);
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK((*due == MonthsDue{MonthOf(2027, 1), 1}));

    // The same time twice: nothing.
    due = MonthsDueBetween(T_2027_01_01, T_2027_01_01);
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK_EQUAL(due->count, 0);

    // The last second of January to the first of February.
    due = MonthsDueBetween(T_2027_02_01 - 1, T_2027_02_01);
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK((*due == MonthsDue{MonthOf(2027, 2), 1}));
}

BOOST_AUTO_TEST_CASE(a_long_gap_runs_every_month_it_passed)
{
    // 20 December 2026 to 5 March 2027: January, February and March.
    auto due{MonthsDueBetween(T_2027_01_01 - 12 * DAY, T_2027_03_01 + 4 * DAY)};
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK((*due == MonthsDue{MonthOf(2027, 1), 3}));

    // 1 January 2027 00:00:00 to 1 April 2027 00:00:00: February, March, April
    // (January ran in the earlier block).
    due = MonthsDueBetween(T_2027_01_01, T_2027_04_01);
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK((*due == MonthsDue{MonthOf(2027, 2), 3}));

    // From 1970 to the last accepted time: every month after January 1970.
    due = MonthsDueBetween(MIN_TIME, MAX_TIME);
    BOOST_REQUIRE(due.has_value());
    BOOST_CHECK((*due == MonthsDue{MonthOf(1970, 2), MonthOf(9999, 12) - MonthOf(1970, 1)}));
}

BOOST_AUTO_TEST_CASE(times_that_are_refused)
{
    BOOST_CHECK(!MonthsDueBetween(T_2027_01_01, T_2027_01_01 - 1).has_value()); // time went back
    BOOST_CHECK(!MonthsDueBetween(T_2027_02_01, T_2027_01_01).has_value());
    BOOST_CHECK(!MonthsDueBetween(-1, T_2027_01_01).has_value());
    BOOST_CHECK(!MonthsDueBetween(T_2027_01_01, MAX_TIME + 1).has_value());
    BOOST_CHECK(!MonthsDueBetween(-5, -1).has_value());
    BOOST_CHECK(MonthsDueBetween(MIN_TIME, MIN_TIME).has_value());
    BOOST_CHECK(MonthsDueBetween(MAX_TIME, MAX_TIME).has_value());
}

BOOST_AUTO_TEST_CASE(a_chain_runs_each_month_once_in_the_right_block)
{
    // A chain from 15 December 2026 over about ten years, with uneven steps
    // between 1 second and about 2 hours, and now and then two blocks at the
    // same time or a gap of 40 days.
    uint64_t seed{20261212};
    auto next = [&seed]() { seed = seed * 6364136223846793005ULL + 1442695040888963407ULL; return seed >> 33; };
    int64_t previous{T_2027_01_01 - 17 * DAY};
    MonthIndex expected{MonthOf(2027, 1)};
    int blocks{0}, blocks_with_several{0};
    while (expected < MonthOf(2037, 1)) {
        int64_t step{static_cast<int64_t>(next() % 7200) + 1};
        const uint64_t kind{next() % 2000};
        if (kind == 0) step = 40 * DAY;
        if (kind == 1 || kind == 2) step = 0;
        const int64_t time{previous + step};
        const auto due{MonthsDueBetween(previous, time)};
        BOOST_REQUIRE(due.has_value());
        BOOST_REQUIRE(due->count >= 0);
        if (due->count > 0) {
            // In order, none skipped, none twice.
            BOOST_REQUIRE_EQUAL(due->first, expected);
            for (int i = 0; i < due->count; ++i) {
                const int64_t midnight{TimeOfFirstDay(due->first + i)};
                // This block is the first one at or after that midnight.
                BOOST_REQUIRE(previous < midnight);
                BOOST_REQUIRE(midnight <= time);
            }
            expected = due->first + due->count;
            if (due->count > 1) ++blocks_with_several;
        } else {
            // No first day lies between the two times.
            BOOST_REQUIRE(TimeOfFirstDay(expected) > time);
        }
        previous = time;
        ++blocks;
    }
    BOOST_CHECK(blocks > 50000);
    BOOST_CHECK(blocks_with_several > 0);
}

BOOST_AUTO_TEST_CASE(one_month_for_every_record)
{
    std::vector<LifeRecord> records;
    records.push_back(Record(1990, 6, 10, "OUSD")); // adult
    records.push_back(Record(2015, 3, 3, "OMXN"));  // child
    records.push_back(Record(1975, 8, 8, "OMXN"));  // adult, will be recorded dead
    records.push_back(Record(1980, 1, 1, ""));      // no currency: rejected
    records.push_back(Record(1985, 5, 5, "OEUR"));  // never verified
    for (size_t i : {size_t{0}, size_t{1}, size_t{2}, size_t{3}}) {
        BOOST_REQUIRE(ApplyVerified(records[i], T_2027_01_01 - 20 * DAY, MAX_TIME) == Applied::OK);
    }

    // 1 January 2027.
    MonthRun jan{RunMonth(records, MonthOf(2027, 1))};
    BOOST_REQUIRE_EQUAL(jan.rejected.size(), 1U);
    BOOST_CHECK_EQUAL(jan.rejected[0], 3U);
    BOOST_REQUIRE_EQUAL(jan.credits.size(), 3U);
    BOOST_CHECK_EQUAL(jan.credits[0].person, 0U);
    BOOST_CHECK_EQUAL(jan.credits[0].amount, 70000);
    BOOST_CHECK(!jan.credits[0].locked);
    BOOST_CHECK_EQUAL(jan.credits[1].person, 1U);
    BOOST_CHECK_EQUAL(jan.credits[1].amount, 42000);
    BOOST_CHECK(jan.credits[1].locked);
    BOOST_CHECK_EQUAL(jan.credits[2].person, 2U);
    BOOST_CHECK_EQUAL(jan.credits[2].amount, 70000);
    BOOST_REQUIRE_EQUAL(jan.new_coins.size(), 2U);
    BOOST_CHECK_EQUAL(jan.new_coins.at("OUSD"), 70000);
    BOOST_CHECK_EQUAL(jan.new_coins.at("OMXN"), 112000);

    // A death accepted on 15 January 2027: no payment on 1 February.
    BOOST_REQUIRE(ApplyDeath(records[2], T_2027_01_01 + 14 * DAY) == Applied::OK);
    MonthRun feb{RunMonth(records, MonthOf(2027, 2))};
    BOOST_REQUIRE_EQUAL(feb.credits.size(), 2U);
    BOOST_CHECK_EQUAL(feb.new_coins.at("OMXN"), 42000);

    // The same lives read by part 1 give the same runs.
    std::vector<Person> people;
    for (const LifeRecord& r : records) {
        Person p{ToPerson(r)};
        people.push_back(p);
    }
    BOOST_CHECK(SameRun(jan, RunMonth(people, MonthOf(2027, 1))));
    BOOST_CHECK(SameRun(feb, RunMonth(people, MonthOf(2027, 2))));
}

BOOST_AUTO_TEST_CASE(an_event_in_the_block_that_runs_the_month)
{
    // The block's time is 1 February 2027 00:00:00 exactly and it carries a
    // verification: applied before the run (rule R20), it is paid that day.
    std::vector<LifeRecord> records{Record(1990, 6, 10)};
    const auto due{MonthsDueBetween(T_2027_02_01 - 600, T_2027_02_01)};
    BOOST_REQUIRE(due.has_value());
    BOOST_REQUIRE_EQUAL(due->count, 1);
    BOOST_CHECK_EQUAL(RunMonth(records, due->first).credits.size(), 0U); // run first: not paid
    BOOST_REQUIRE(ApplyVerified(records[0], T_2027_02_01, MAX_TIME) == Applied::OK);
    BOOST_CHECK_EQUAL(RunMonth(records, due->first).credits.size(), 1U); // events first: paid

    // One second later the order no longer matters: February is not paid.
    std::vector<LifeRecord> late{Record(1990, 6, 10)};
    BOOST_REQUIRE(ApplyVerified(late[0], T_2027_02_01 + 1, MAX_TIME) == Applied::OK);
    BOOST_CHECK_EQUAL(RunMonth(late, MonthOf(2027, 2)).credits.size(), 0U);
    BOOST_CHECK_EQUAL(RunMonth(late, MonthOf(2027, 3)).credits.size(), 1U);

    // A death accepted at 00:00:00 exactly: that day is not paid.
    std::vector<LifeRecord> dead{Record(1990, 6, 10)};
    BOOST_REQUIRE(ApplyVerified(dead[0], T_2027_01_01, MAX_TIME) == Applied::OK);
    BOOST_REQUIRE(ApplyDeath(dead[0], T_2027_02_01) == Applied::OK);
    BOOST_CHECK_EQUAL(RunMonth(dead, MonthOf(2027, 1)).credits.size(), 1U);
    BOOST_CHECK_EQUAL(RunMonth(dead, MonthOf(2027, 2)).credits.size(), 0U);
}

BOOST_AUTO_TEST_CASE(a_chain_pays_what_the_statements_say)
{
    // Three lives on a chain of one block a day at 12:00, from 20 December
    // 2026 to the end of 2032. Events are applied at their block's time, then
    // the block's months run. The total paid on the chain must equal the
    // statements of part 1.
    std::vector<LifeRecord> records;
    records.push_back(Record(1990, 6, 10, "OUSD"));
    records.push_back(Record(2012, 9, 20, "OMXN")); // turns 18 in September 2030
    records.push_back(Record(1960, 2, 29, "OEUR"));

    const int64_t start{T_2027_01_01 - 12 * DAY + DAY / 2};
    std::vector<Units> locked(records.size(), 0), spendable(records.size(), 0);
    std::map<std::string, Units> created;
    int months_run{0};
    int64_t previous{start - DAY};
    for (int day = 0; day < 2204; ++day) { // the last block: 31 December 2032
        const int64_t time{start + day * DAY};
        // Events of this block.
        if (day == 0) {
            for (LifeRecord& r : records) BOOST_REQUIRE(ApplyVerified(r, time, time + 400 * DAY) == Applied::OK);
        }
        if (day == 300) BOOST_REQUIRE(ApplyVerified(records[0], time, MAX_TIME) == Applied::OK); // renewed in time
        if (day == 500) BOOST_REQUIRE(ApplyVerified(records[1], time, MAX_TIME) == Applied::OK); // renewed after a lapse
        if (day == 900) BOOST_REQUIRE(ApplyDeath(records[2], time) == Applied::OK); // after its period lapsed
        if (day == 1000) BOOST_REQUIRE(ApplyEnded(records[0], time) == Applied::OK);
        if (day == 1100) BOOST_REQUIRE(ApplyVerified(records[0], time, MAX_TIME) == Applied::OK);
        // Months of this block.
        const auto due{MonthsDueBetween(previous, time)};
        BOOST_REQUIRE(due.has_value());
        for (int i = 0; i < due->count; ++i) {
            const MonthRun run{RunMonth(records, due->first + i)};
            BOOST_REQUIRE(run.rejected.empty());
            for (const Credit& c : run.credits) (c.locked ? locked : spendable)[c.person] += c.amount;
            for (const auto& [currency, units] : run.new_coins) created[currency] += units;
            ++months_run;
        }
        previous = time;
    }
    BOOST_CHECK_EQUAL(months_run, 72); // January 2027 to December 2032
    BOOST_CHECK(records[2].deceased);
    std::map<std::string, Units> issued;
    for (size_t i = 0; i < records.size(); ++i) {
        const Statement s{StatementAt(ToPerson(records[i]), MonthOf(2032, 12))};
        BOOST_CHECK_EQUAL(s.paid_locked, locked[i]);
        BOOST_CHECK_EQUAL(s.paid_spendable, spendable[i]);
        issued[s.currency] += s.total_issued;
    }
    BOOST_CHECK(created == issued);
    // Worked by hand. Record 0: verified without a break from 20 December 2026
    // to day 1000 (15 September 2029), again from day 1100 (24 December 2029):
    // January 2027 to September 2029 = 33 payments, January 2030 to December
    // 2032 = 36 payments, 69 x 700 O.
    BOOST_CHECK_EQUAL(spendable[0], 69 * 70000);
    // Record 1: first period ends on day 400 (24 January 2028): 13 payments;
    // again from day 500 (3 May 2028): June 2028 to December 2032 = 55
    // payments. 18 on 20 September 2030, so 700 O from October 2030:
    // 27 payments at 700 O, 13 + 28 = 41 at 420 O.
    BOOST_CHECK_EQUAL(locked[1], 41 * 42000);
    BOOST_CHECK_EQUAL(spendable[1], 27 * 70000);
    // Record 2: verified to day 400 only (13 payments), death recorded on day 900.
    BOOST_CHECK_EQUAL(spendable[2], 13 * 70000);
}

BOOST_AUTO_TEST_SUITE_END()
