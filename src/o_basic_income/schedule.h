// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_O_BASIC_INCOME_SCHEDULE_H
#define BITCOIN_O_BASIC_INCOME_SCHEDULE_H

#include <o_basic_income/life_record.h>

#include <cstdint>
#include <optional>
#include <vector>

/**
 * Basic income, part 3: when the monthly payment runs on a chain.
 *
 * Still plain arithmetic: no block, no database, no clock of the machine.
 * The caller gives two times of the chain: the time of a block and the time
 * of the block before it.
 *
 * Rules, continuing the lists of accrual.h and life_record.h:
 *
 *  R16  The payment of a month runs in the first block whose chain time is at
 *       or after 00:00:00 UTC of the first day of that month.
 *       (decided 12 December 2026: the 1st of the month)
 *  R17  The chain time must never go back from one block to the next. A
 *       block's own timestamp can; the median time of the blocks before it
 *       cannot. Which of the chain's times is used is the caller's choice and
 *       is not decided here.
 *  R18  If the chain time passes several first days between two blocks, every
 *       one of those months runs in that block, oldest first. No month is
 *       skipped and none runs twice.
 *  R19  The months a block runs depend on that block's two times only. To
 *       take a block off the chain is to undo exactly those months; nothing
 *       has to be remembered beside the chain.
 *  R20  In the block that runs a month, the events of that block are applied
 *       to the records first. It matters for one case only: an event accepted
 *       at 00:00:00 exactly, which rule R14 counts for that day.
 */
namespace OBasicIncome {

/** The months a block runs: `count` months starting at `first`. */
struct MonthsDue {
    MonthIndex first{0};
    int count{0};

    friend bool operator==(const MonthsDue& a, const MonthsDue& b) = default;
};

/** Rules R16 and R18: the months m with previous_time < 00:00:00 of the first
 *  day of m <= time. No value when a time is out of range or when time is
 *  before previous_time (rule R17). */
std::optional<MonthsDue> MonthsDueBetween(int64_t previous_time, int64_t time);

/** One month for every record: the loop of the article, on life records.
 *  Same answer as RunMonth of accrual.h on the same lives. A record that
 *  fails CheckRecord is listed as rejected and is not paid. */
MonthRun RunMonth(const std::vector<LifeRecord>& records, MonthIndex m);

} // namespace OBasicIncome

#endif // BITCOIN_O_BASIC_INCOME_SCHEDULE_H
