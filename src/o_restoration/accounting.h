// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_O_RESTORATION_ACCOUNTING_H
#define BITCOIN_O_RESTORATION_ACCOUNTING_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/**
 * Planetary restoration, part 1: the accounting of a restoration contract.
 *
 * Plain arithmetic on whole numbers: no block, no database, no clock, no
 * signature, no floating point. Nothing here creates a coin: the functions
 * say what a verified result is worth; carrying that into a block is a later
 * step.
 *
 * Rules, each one with its source:
 *
 *  P1  Coins are created on proof only. Accepting a contract creates nothing
 *      and locks nothing: it reserves a quantity of the category's budget.
 *      (article, "no proof, no mint"; decided 12 December 2026)
 *  P2  A budget is a cap in physical units for one category (tons, kg,
 *      trees...): the damage to undo. Quantity reserved by open contracts,
 *      plus quantity restored, plus quantity paid for and not restored
 *      (rule P12), never exceeds the cap.
 *  P3  A price is data, not a constant: the terms of a contract carry the
 *      price per unit, fixed when the contract is accepted.
 *      (decided 12 December 2026: prices are to be set and may follow the
 *      market; fixing the price at acceptance is a reading)
 *  P4  The price is the same for every country: it is expressed in one
 *      reference. The performer is paid in the currency of the place of
 *      birth: the reference amount is converted at payment with a rate that
 *      the caller supplies. (decided 12 December 2026; which reference and
 *      which rate are not defined here)
 *  P5  A contract is paid in stages. Each stage has a share of the price, in
 *      ten-thousandths; the shares add up to the whole. Each stage is claimed
 *      and verified on its own, with its own quantity.
 *      (article: 30% at planting, 40% at 12 months, 30% at 24 months)
 *  P6  A claim is verified by several validation points. Every point of the
 *      contract must confirm it; one refusal refuses the claim. The verified
 *      quantity is the lowest quantity confirmed.
 *      (decided 12 December 2026: multiple validation points; who they are is
 *      not defined; "all of them" and "the lowest" are readings)
 *  P7  A refused claim pays nothing and may be made again until the deadline.
 *      (article: "funds stay for retry within scope")
 *  P8  Payment of a stage, in the reference:
 *      floor(verified quantity x price x share / 10,000);
 *      in the birth currency: floor(reference amount x rate).
 *  P9  When the last stage is paid the contract is complete: its reservation
 *      leaves the budget and the quantity verified at the last stage is
 *      counted as restored.
 *  P10 A contract that is not complete at its deadline expires. Stages
 *      already paid stay paid. What was not paid for returns to the budget
 *      (rule P12).
 *  P11 Events of a contract are applied in time order.
 *  P12 Every unit of a budget can be paid for once. A stage paid for a
 *      verified quantity uses that quantity times the share of the stage
 *      (30% paid on 1,000 trees uses 300 trees). When a contract closes, the
 *      quantity paid for is rounded up to a whole unit; what exceeds the
 *      quantity restored (all of it for an expired contract) stays counted in
 *      the budget as paid for and not restored. So the payments of a category
 *      never exceed its cap at the price of its contracts.
 *      (two-model review, 13 December 2026: an expired contract gave its
 *      whole reservation back, and a contract complete on a small last stage
 *      counted only that stage, so one budget could be paid for without end.
 *      "In proportion to the share" is a reading; the other one is to count
 *      the whole quantity verified at the last paid stage.)
 */
namespace ORestoration {

/** Coin amounts in whole units, 100 units per O (issue #22). */
using Units = int64_t;
/** A physical quantity in the smallest unit of its category. */
using Quantity = int64_t;

inline constexpr Quantity MAX_QUANTITY{1'000'000'000'000};
inline constexpr Units MAX_PRICE{1'000'000};
inline constexpr int64_t MAX_RATE_TERM{1'000'000'000};
inline constexpr Units MAX_AMOUNT{4'000'000'000'000'000'000};
inline constexpr Quantity MAX_CAP{4'000'000'000'000'000'000};
inline constexpr int SHARE_TOTAL{10000};
inline constexpr int MAX_STAGES{16};
/** A claim is never accepted on one confirmation alone (decided 12 December 2026:
 *  two or three points). Two is the least a contract may ask for. */
inline constexpr int MIN_VALIDATION_POINTS{2};
inline constexpr int MAX_VALIDATION_POINTS{64};
/** Times are seconds since 1970-01-01 00:00:00 UTC, as a block carries them. */
inline constexpr int64_t MIN_TIME{0};
inline constexpr int64_t MAX_TIME{253402214400};
/** A validation point that has not answered the open claim. */
inline constexpr Quantity NO_ANSWER{-1};

/** floor(a x b / c) without a number wider than 64 bits. No value when an
 *  input is out of range (a < 0, b or c outside 0..MAX_RATE_TERM, c = 0) or
 *  when the result is above MAX_AMOUNT. */
std::optional<int64_t> MulDivFloor(int64_t a, int64_t b, int64_t c);

/** Units of the performer's birth currency for one unit of the reference: num / den. */
struct Rate {
    int64_t num{1};
    int64_t den{1};
};

/** What is offered for one unit of verified work in a category. */
struct Terms {
    uint32_t category{0};
    Units price_per_unit{0};        //!< in the reference, the same for every country
    std::vector<int> stage_shares;  //!< ten-thousandths, adding up to SHARE_TOTAL
    int validation_points{0};       //!< confirmations each claim needs, MIN_VALIDATION_POINTS at least

    friend bool operator==(const Terms& a, const Terms& b) = default;
};

bool CheckTerms(const Terms& t);

/** The budget of one category (rule P2). */
struct Budget {
    uint32_t category{0};
    Quantity cap{0};
    Quantity reserved{0};  //!< by open contracts
    Quantity restored{0};  //!< verified at the last stage of completed contracts
    Quantity paid_not_restored{0};  //!< paid for in closed contracts beyond what they restored (rule P12)

    friend bool operator==(const Budget& a, const Budget& b) = default;
};

bool CheckBudget(const Budget& b);

enum class State : uint8_t { OPEN, COMPLETED, EXPIRED };

struct Contract {
    Terms terms;                      //!< fixed at acceptance
    std::string birth_currency;       //!< the performer's, fixed at acceptance
    Quantity quantity{0};             //!< the goal, reserved in the budget
    int64_t deadline{0};
    State state{State::OPEN};
    int stage{0};                     //!< the next stage to pay
    bool claim_open{false};
    Quantity claimed{0};
    std::vector<Quantity> confirmed;  //!< one per validation point, NO_ANSWER until it confirms
    Quantity last_verified{0};        //!< quantity verified at the last paid stage
    Units paid_reference{0};
    Units paid{0};                    //!< in the birth currency
    int64_t paid_units{0};            //!< quantity paid for, in ten-thousandths of a unit: sum of verified x share (rule P12)
    int64_t last_event{0};

    friend bool operator==(const Contract& a, const Contract& b) = default;
};

enum class Result {
    OK,
    BAD_TERMS,
    BAD_BUDGET,
    WRONG_BUDGET,      //!< the budget is of another category
    BAD_QUANTITY,
    BAD_CURRENCY,
    BAD_TIME,
    OVER_BUDGET,       //!< the cap has no room for that quantity
    NOT_OPEN,
    OUT_OF_ORDER,      //!< older than the contract's last event
    PAST_DEADLINE,
    CLAIM_PENDING,     //!< a claim is already being verified
    NO_CLAIM,
    BAD_POINT,
    ALREADY_ANSWERED,
    BAD_RATE,
    AMOUNT_TOO_LARGE,
    NOT_DUE,           //!< the deadline has not come
};

/** Accepts a contract: reserves `quantity` in the budget and fills `out`.
 *  Creates no coin (rule P1). Nothing changes unless the answer is OK. */
Result Accept(Budget& b, const Terms& terms, const std::string& birth_currency, Quantity quantity,
              int64_t time, int64_t deadline, Contract& out);

/** The performer claims the current stage for a quantity (at most the goal).
 *  Nothing changes unless the answer is OK. */
Result SubmitClaim(Contract& c, Quantity quantity, int64_t time);

struct Outcome {
    Result result{Result::OK};
    bool settled{false};        //!< the claim is closed: paid, or refused
    bool paid{false};
    Quantity verified{0};
    Units amount_reference{0};
    Units amount{0};            //!< in the performer's birth currency: the coins to create
};

/** One validation point answers the open claim: it confirms a quantity (at
 *  most the claim) or refuses. The claim is paid when the last point
 *  confirms; `rate` is used for that payment. Nothing changes unless the
 *  result is OK. */
Outcome Validate(Contract& c, Budget& b, int point, bool accept, Quantity confirmed, const Rate& rate, int64_t time);

/** Closes a contract that is not complete at its deadline (rule P10).
 *  Nothing changes unless the answer is OK. */
Result Expire(Contract& c, Budget& b, int64_t time);

} // namespace ORestoration

#endif // BITCOIN_O_RESTORATION_ACCOUNTING_H
