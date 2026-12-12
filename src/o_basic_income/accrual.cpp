// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <o_basic_income/accrual.h>

#include <algorithm>
#include <cassert>
#include <tuple>

namespace OBasicIncome {

namespace {

bool IsLeapYear(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

int DaysInMonth(int y, int m)
{
    static constexpr int DAYS[12]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return (m == 2 && IsLeapYear(y)) ? 29 : DAYS[m - 1];
}

/** True when the first day of month m lies inside one verified span. */
bool IsVerifiedOn(const Person& p, const Date& day)
{
    for (const VerifiedSpan& s : p.verified) {
        if (!Before(day, s.from) && Before(day, s.until)) return true;
    }
    return false;
}

} // namespace

bool Before(const Date& a, const Date& b)
{
    return std::tie(a.year, a.month, a.day) < std::tie(b.year, b.month, b.day);
}

bool IsValidDate(const Date& d)
{
    if (d.year < MIN_YEAR || d.year > MAX_YEAR) return false;
    if (d.month < 1 || d.month > 12) return false;
    return d.day >= 1 && d.day <= DaysInMonth(d.year, d.month);
}

MonthIndex MonthOf(int year, int month)
{
    return static_cast<MonthIndex>(year * 12 + (month - 1));
}

MonthIndex MonthOf(const Date& d)
{
    return MonthOf(d.year, d.month);
}

Date FirstDayOf(MonthIndex m)
{
    return Date{m / 12, m % 12 + 1, 1};
}

Date DateOfUnixTime(int64_t seconds)
{
    // Days since 1970-01-01, rounded toward the past for times before 1970.
    int64_t days = seconds / 86400;
    if (seconds % 86400 < 0) --days;
    // Civil date from a day count (Howard Hinnant's public domain algorithm).
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const int64_t doe = days - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp < 10 ? mp + 3 : mp - 9;
    const int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    return Date{static_cast<int>(y), static_cast<int>(m), static_cast<int>(d)};
}

Check CheckPerson(const Person& p)
{
    if (!IsValidDate(p.birth)) return Check::BAD_BIRTH_DATE;
    if (p.birth_currency.empty()) return Check::BAD_CURRENCY;
    const Date* previous_until{nullptr};
    for (const VerifiedSpan& s : p.verified) {
        if (!IsValidDate(s.from) || !IsValidDate(s.until)) return Check::BAD_SPAN_DATE;
        if (!Before(s.from, s.until)) return Check::EMPTY_SPAN;
        if (Before(s.from, p.birth)) return Check::SPAN_BEFORE_BIRTH;
        if (previous_until && Before(s.from, *previous_until)) return Check::SPANS_NOT_ORDERED;
        previous_until = &s.until;
    }
    return Check::OK;
}

MonthIndex FirstMonthAtSpendAge(const Date& birth)
{
    // The 18th birthday falls in the month 216 months after the birth month.
    // Its first day is at or after the birthday only for a birth on day 1.
    // A birth on 29 February needs no special case: the next first day of a
    // month is 1 March under either reading of that birthday.
    const MonthIndex birthday_month = MonthOf(birth) + SPEND_AGE_YEARS * 12;
    return birth.day == 1 ? birthday_month : birthday_month + 1;
}

bool IsAtSpendAge(const Date& birth, MonthIndex m)
{
    return m >= FirstMonthAtSpendAge(birth);
}

Payment PaymentFor(const Person& p, MonthIndex m)
{
    const Date day{FirstDayOf(m)};
    if (!IsValidDate(day)) return {};
    if (Before(day, p.birth)) return {};
    if (!IsVerifiedOn(p, day)) return {};
    if (IsAtSpendAge(p.birth, m)) return {true, MONTHLY_FROM_SPEND_AGE, false};
    return {true, MONTHLY_UNDER_SPEND_AGE, true};
}

int ReleaseDaysElapsed(const Date& birth, MonthIndex m)
{
    const int64_t n = int64_t{m} - FirstMonthAtSpendAge(birth) + 1;
    return static_cast<int>(std::clamp<int64_t>(n, 0, RELEASE_PARTS));
}

Units ReleasedAfter(Units locked_total, int release_days)
{
    assert(locked_total >= 0);
    const int n = std::clamp(release_days, 0, RELEASE_PARTS);
    // floor(locked_total * n / RELEASE_PARTS), written so that no product can
    // exceed a 64-bit number whatever the total.
    return locked_total / RELEASE_PARTS * n + (locked_total % RELEASE_PARTS) * n / RELEASE_PARTS;
}

Statement StatementAt(const Person& p, MonthIndex through)
{
    Statement s;
    s.currency = p.birth_currency;
    const MonthIndex last = std::min(through, MonthOf(MAX_YEAR, 12));
    for (MonthIndex m = MonthOf(p.birth); m <= last; ++m) {
        const Payment pay{PaymentFor(p, m)};
        if (!pay.due) continue;
        if (pay.locked) {
            ++s.payments_locked;
            s.paid_locked += pay.amount;
        } else {
            ++s.payments_spendable;
            s.paid_spendable += pay.amount;
        }
    }
    s.released = ReleasedAfter(s.paid_locked, ReleaseDaysElapsed(p.birth, last));
    s.still_locked = s.paid_locked - s.released;
    s.spendable = s.paid_spendable + s.released;
    s.total_issued = s.paid_locked + s.paid_spendable;
    return s;
}

MonthRun RunMonth(const std::vector<Person>& people, MonthIndex m)
{
    MonthRun run;
    for (size_t i = 0; i < people.size(); ++i) {
        const Person& p{people[i]};
        if (CheckPerson(p) != Check::OK) {
            run.rejected.push_back(i);
            continue;
        }
        const Payment pay{PaymentFor(p, m)};
        if (!pay.due) continue;
        run.credits.push_back({i, pay.amount, pay.locked});
        run.new_coins[p.birth_currency] += pay.amount;
    }
    return run;
}

} // namespace OBasicIncome
