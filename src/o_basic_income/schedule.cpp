// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <o_basic_income/schedule.h>

namespace OBasicIncome {

std::optional<MonthsDue> MonthsDueBetween(int64_t previous_time, int64_t time)
{
    if (previous_time < MIN_TIME || time > MAX_TIME) return std::nullopt;
    if (time < previous_time) return std::nullopt;
    // The first day of the month that holds a time is at or before that time:
    // the months that started after previous_time, up to time, are the ones
    // after the month of previous_time up to the month of time.
    const MonthIndex month_before{MonthOf(DateOfUnixTime(previous_time))};
    const MonthIndex month_now{MonthOf(DateOfUnixTime(time))};
    return MonthsDue{month_before + 1, month_now - month_before};
}

MonthRun RunMonth(const std::vector<LifeRecord>& records, MonthIndex m)
{
    MonthRun run;
    for (size_t i = 0; i < records.size(); ++i) {
        const LifeRecord& r{records[i]};
        if (CheckRecord(r) != RecordCheck::OK) {
            run.rejected.push_back(i);
            continue;
        }
        const Payment pay{PaymentFor(r, m)};
        if (!pay.due) continue;
        run.credits.push_back({i, pay.amount, pay.locked});
        run.new_coins[r.birth_currency] += pay.amount;
    }
    return run;
}

} // namespace OBasicIncome
