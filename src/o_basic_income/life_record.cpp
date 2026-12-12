// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <o_basic_income/life_record.h>

#include <algorithm>

namespace OBasicIncome {

namespace {

constexpr int64_t DAY{86400};

bool IsValidTime(int64_t t)
{
    return t >= MIN_TIME && t <= MAX_TIME;
}

/** Days from 1970-01-01 to a date (Howard Hinnant's public domain algorithm). */
int64_t DaysFromCivil(int64_t y, int64_t m, int64_t d)
{
    y -= m <= 2 ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/** The first day whose 00:00:00 is at or after time t (t within range, so not negative). */
Date FirstMidnightAtOrAfter(int64_t t)
{
    return DateOfUnixTime((t + DAY - 1) / DAY * DAY);
}

/** True when the last period is still running at time `at` (at is not before the last event). */
bool HasOpenPeriodAt(const LifeRecord& r, int64_t at)
{
    return !r.verified.empty() && at < r.verified.back().until;
}

/** Ends the last period at time `at`; at is not before its start. */
void CloseOpenPeriod(LifeRecord& r, int64_t at)
{
    if (at <= r.verified.back().from) {
        r.verified.pop_back(); // ended at the second it started: no period at all
    } else {
        r.verified.back().until = at;
    }
}

} // namespace

MonthIndex FirstMonthOf(const Date& birth)
{
    return birth.day == 1 ? MonthOf(birth) : MonthOf(birth) + 1;
}

int64_t TimeOfFirstDay(MonthIndex m)
{
    return DaysFromCivil(m / 12, m % 12 + 1, 1) * DAY;
}

RecordCheck CheckRecord(const LifeRecord& r)
{
    if (r.first_month < MIN_MONTH || r.first_month > MAX_MONTH) return RecordCheck::BAD_FIRST_MONTH;
    if (r.birth_currency.empty()) return RecordCheck::BAD_CURRENCY;
    int64_t previous_until{MIN_TIME};
    for (const TimeSpan& s : r.verified) {
        if (!IsValidTime(s.from) || !IsValidTime(s.until) || s.from >= s.until) return RecordCheck::BAD_SPAN;
        if (s.from < previous_until) return RecordCheck::SPANS_NOT_ORDERED;
        previous_until = s.until;
    }
    if (!IsValidTime(r.last_event)) return RecordCheck::BAD_LAST_EVENT;
    if (!r.verified.empty() && r.last_event < r.verified.back().from) return RecordCheck::BAD_LAST_EVENT;
    if (r.deceased && !r.verified.empty() && r.verified.back().until > r.last_event) return RecordCheck::BAD_DEATH;
    return RecordCheck::OK;
}

Applied ApplyVerified(LifeRecord& r, int64_t at, int64_t until)
{
    if (!IsValidTime(at) || !IsValidTime(until)) return Applied::BAD_TIME;
    if (until <= at) return Applied::BAD_PERIOD;
    if (r.deceased) return Applied::DECEASED;
    if (at < r.last_event) return Applied::OUT_OF_ORDER;
    if (!r.verified.empty() && at <= r.verified.back().until) {
        // Rule R11: still open, or ending at this very second.
        r.verified.back().until = std::max(r.verified.back().until, until);
    } else {
        r.verified.push_back({at, until});
    }
    r.last_event = at;
    return Applied::OK;
}

Applied ApplyEnded(LifeRecord& r, int64_t at)
{
    if (!IsValidTime(at)) return Applied::BAD_TIME;
    if (r.deceased) return Applied::DECEASED;
    if (at < r.last_event) return Applied::OUT_OF_ORDER;
    if (!HasOpenPeriodAt(r, at)) return Applied::NOT_VERIFIED;
    CloseOpenPeriod(r, at);
    r.last_event = at;
    return Applied::OK;
}

Applied ApplyDeath(LifeRecord& r, int64_t at)
{
    if (!IsValidTime(at)) return Applied::BAD_TIME;
    if (r.deceased) return Applied::DECEASED;
    if (at < r.last_event) return Applied::OUT_OF_ORDER;
    if (HasOpenPeriodAt(r, at)) CloseOpenPeriod(r, at);
    r.deceased = true;
    r.last_event = at;
    return Applied::OK;
}

bool IsVerifiedAt(const LifeRecord& r, int64_t t)
{
    for (const TimeSpan& s : r.verified) {
        if (t >= s.from && t < s.until) return true;
    }
    return false;
}

Payment PaymentFor(const LifeRecord& r, MonthIndex m)
{
    if (m < r.first_month || m > MAX_MONTH) return {};
    if (!IsVerifiedAt(r, TimeOfFirstDay(m))) return {};
    if (m >= r.first_month + SPEND_AGE_YEARS * 12) return {true, MONTHLY_FROM_SPEND_AGE, false};
    return {true, MONTHLY_UNDER_SPEND_AGE, true};
}

Person ToPerson(const LifeRecord& r)
{
    Person p;
    p.birth = FirstDayOf(r.first_month);
    p.birth_currency = r.birth_currency;
    for (const TimeSpan& s : r.verified) {
        // A first day of a month D is inside the period when
        // from <= 00:00:00 of D < until: both ends round up to a midnight.
        Date from{FirstMidnightAtOrAfter(s.from)};
        const Date until{FirstMidnightAtOrAfter(s.until)};
        if (Before(from, p.birth)) from = p.birth; // no payment before the first month anyway
        if (!Before(from, until)) continue;        // holds no midnight: no payment day
        p.verified.push_back({from, until});
    }
    return p;
}

} // namespace OBasicIncome
