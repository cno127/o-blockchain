// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <o_restoration/accounting.h>

#include <algorithm>

namespace ORestoration {

namespace {

bool IsValidTime(int64_t t)
{
    return t >= MIN_TIME && t <= MAX_TIME;
}

bool IsValidRate(const Rate& r)
{
    return r.num > 0 && r.num <= MAX_RATE_TERM && r.den > 0 && r.den <= MAX_RATE_TERM;
}

void ClearClaim(Contract& c)
{
    c.claim_open = false;
    c.claimed = 0;
    std::fill(c.confirmed.begin(), c.confirmed.end(), NO_ANSWER);
}

Outcome Refuse(Result r)
{
    Outcome o;
    o.result = r;
    return o;
}

} // namespace

std::optional<int64_t> MulDivFloor(int64_t a, int64_t b, int64_t c)
{
    if (a < 0 || b < 0 || c <= 0 || b > MAX_RATE_TERM || c > MAX_RATE_TERM) return std::nullopt;
    // a = q x c + r with r < c, so a x b / c = q x b + r x b / c, and r x b
    // stays below 10^18.
    const int64_t q{a / c};
    if (b != 0 && q > MAX_AMOUNT / b) return std::nullopt;
    const int64_t result{q * b + (a % c) * b / c};
    if (result > MAX_AMOUNT) return std::nullopt;
    return result;
}

bool CheckTerms(const Terms& t)
{
    if (t.price_per_unit < 1 || t.price_per_unit > MAX_PRICE) return false;
    if (t.stage_shares.empty() || t.stage_shares.size() > static_cast<size_t>(MAX_STAGES)) return false;
    int total{0};
    for (int share : t.stage_shares) {
        if (share < 1 || share > SHARE_TOTAL) return false;
        total += share;
    }
    if (total != SHARE_TOTAL) return false;
    return t.validation_points >= MIN_VALIDATION_POINTS && t.validation_points <= MAX_VALIDATION_POINTS;
}

namespace {
/** Rule P12: the quantity a contract has been paid for, a started unit counting
 *  as a whole one. At most the contract's quantity. */
Quantity PaidFor(const Contract& c)
{
    return (c.paid_units + SHARE_TOTAL - 1) / SHARE_TOTAL;
}
} // namespace

bool CheckBudget(const Budget& b)
{
    if (b.cap < 0 || b.cap > MAX_CAP) return false;
    if (b.reserved < 0 || b.restored < 0 || b.paid_not_restored < 0) return false;
    if (b.reserved > b.cap || b.restored > b.cap - b.reserved) return false;
    return b.paid_not_restored <= b.cap - b.reserved - b.restored;
}

Result Accept(Budget& b, const Terms& terms, const std::string& birth_currency, Quantity quantity,
              int64_t time, int64_t deadline, Contract& out)
{
    if (!CheckTerms(terms)) return Result::BAD_TERMS;
    if (!CheckBudget(b)) return Result::BAD_BUDGET;
    if (terms.category != b.category) return Result::WRONG_BUDGET;
    if (birth_currency.empty()) return Result::BAD_CURRENCY;
    if (quantity < 1 || quantity > MAX_QUANTITY) return Result::BAD_QUANTITY;
    if (!IsValidTime(time) || !IsValidTime(deadline) || deadline <= time) return Result::BAD_TIME;
    if (quantity > b.cap - b.reserved - b.restored - b.paid_not_restored) return Result::OVER_BUDGET;

    b.reserved += quantity;
    Contract c;
    c.terms = terms;
    c.birth_currency = birth_currency;
    c.quantity = quantity;
    c.deadline = deadline;
    c.confirmed.assign(terms.validation_points, NO_ANSWER);
    c.last_event = time;
    out = c;
    return Result::OK;
}

Result SubmitClaim(Contract& c, Quantity quantity, int64_t time)
{
    if (!IsValidTime(time)) return Result::BAD_TIME;
    if (c.state != State::OPEN) return Result::NOT_OPEN;
    if (time < c.last_event) return Result::OUT_OF_ORDER;
    if (time >= c.deadline) return Result::PAST_DEADLINE;
    if (c.claim_open) return Result::CLAIM_PENDING;
    if (quantity < 1 || quantity > c.quantity) return Result::BAD_QUANTITY;
    c.claim_open = true;
    c.claimed = quantity;
    c.last_event = time;
    return Result::OK;
}

Outcome Validate(Contract& c, Budget& b, int point, bool accept, Quantity confirmed, const Rate& rate, int64_t time)
{
    if (!IsValidTime(time)) return Refuse(Result::BAD_TIME);
    if (b.category != c.terms.category) return Refuse(Result::WRONG_BUDGET);
    if (c.state != State::OPEN) return Refuse(Result::NOT_OPEN);
    // An open contract's reservation is in its budget.
    if (!CheckBudget(b) || b.reserved < c.quantity) return Refuse(Result::BAD_BUDGET);
    if (time < c.last_event) return Refuse(Result::OUT_OF_ORDER);
    if (time >= c.deadline) return Refuse(Result::PAST_DEADLINE);
    if (!c.claim_open) return Refuse(Result::NO_CLAIM);
    if (point < 0 || point >= static_cast<int>(c.confirmed.size())) return Refuse(Result::BAD_POINT);
    if (c.confirmed[point] != NO_ANSWER) return Refuse(Result::ALREADY_ANSWERED);
    if (!IsValidRate(rate)) return Refuse(Result::BAD_RATE);

    Outcome out;
    if (!accept) {
        // Rule P6: one refusal refuses the claim. Rule P7: it may be made again.
        ClearClaim(c);
        c.last_event = time;
        out.settled = true;
        return out;
    }
    if (confirmed < 1 || confirmed > c.claimed) return Refuse(Result::BAD_QUANTITY);

    Quantity verified{confirmed};
    bool all_answered{true};
    for (int i = 0; i < static_cast<int>(c.confirmed.size()); ++i) {
        if (i == point) continue;
        if (c.confirmed[i] == NO_ANSWER) {
            all_answered = false;
            break;
        }
        verified = std::min(verified, c.confirmed[i]);
    }
    if (!all_answered) {
        c.confirmed[point] = confirmed;
        c.last_event = time;
        return out;
    }

    // Rule P8. verified x price is at most 10^18.
    const auto reference{MulDivFloor(verified * c.terms.price_per_unit, c.terms.stage_shares[c.stage], SHARE_TOTAL)};
    const auto amount{reference ? MulDivFloor(*reference, rate.num, rate.den) : std::nullopt};
    if (!amount || c.paid > MAX_AMOUNT - *amount) return Refuse(Result::AMOUNT_TOO_LARGE);

    c.paid_reference += *reference;
    c.paid += *amount;
    // Rule P12. At most quantity x 10,000 over the stages: 10^16.
    c.paid_units += verified * c.terms.stage_shares[c.stage];
    c.last_verified = verified;
    ++c.stage;
    ClearClaim(c);
    c.last_event = time;
    if (c.stage == static_cast<int>(c.terms.stage_shares.size())) {
        // Rule P9.
        c.state = State::COMPLETED;
        b.reserved -= c.quantity;
        b.restored += verified;
        // Rule P12: what was paid for beyond the quantity restored.
        const Quantity paid_for{PaidFor(c)};
        if (paid_for > verified) b.paid_not_restored += paid_for - verified;
    }
    out.settled = true;
    out.paid = true;
    out.verified = verified;
    out.amount_reference = *reference;
    out.amount = *amount;
    return out;
}

Result Expire(Contract& c, Budget& b, int64_t time)
{
    if (!IsValidTime(time)) return Result::BAD_TIME;
    if (b.category != c.terms.category) return Result::WRONG_BUDGET;
    if (c.state != State::OPEN) return Result::NOT_OPEN;
    if (!CheckBudget(b) || b.reserved < c.quantity) return Result::BAD_BUDGET;
    if (time < c.last_event) return Result::OUT_OF_ORDER;
    if (time < c.deadline) return Result::NOT_DUE;
    c.state = State::EXPIRED;
    ClearClaim(c);
    c.last_event = time;
    b.reserved -= c.quantity;
    // Rule P12: what was paid for does not return to the budget.
    b.paid_not_restored += PaidFor(c);
    return Result::OK;
}

} // namespace ORestoration
