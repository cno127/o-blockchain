// Copyright (c) 2026 The O Blockchain Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Planetary restoration, part 1: the accounting of a restoration contract
// (o_restoration/accounting.h). No node, no chain, no fixture.
// The prices below are examples for the arithmetic, not decisions.

#include <o_restoration/accounting.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

using namespace ORestoration;

namespace {

constexpr uint32_t PLASTIC{1};
constexpr uint32_t TREES{2};
const Rate ONE{1, 1};

/** Plastic: 10.00 of the reference per kg, one stage, three validation points. */
Terms PlasticTerms()
{
    Terms t;
    t.category = PLASTIC;
    t.price_per_unit = 1000;
    t.stage_shares = {10000};
    t.validation_points = 3;
    return t;
}

/** Trees: 18.00 of the reference per tree, 30% / 40% / 30%, two validation points. */
Terms TreeTerms()
{
    Terms t;
    t.category = TREES;
    t.price_per_unit = 1800;
    t.stage_shares = {3000, 4000, 3000};
    t.validation_points = 2;
    return t;
}

Budget MakeBudget(uint32_t category, Quantity cap)
{
    Budget b;
    b.category = category;
    b.cap = cap;
    return b;
}

/** Every point confirms `quantity`; returns the outcome of the last answer. */
Outcome ConfirmAll(Contract& c, Budget& b, Quantity quantity, const Rate& rate, int64_t time)
{
    Outcome last;
    for (int point = 0; point < c.terms.validation_points; ++point) {
        last = Validate(c, b, point, true, quantity, rate, time);
        BOOST_REQUIRE(last.result == Result::OK);
    }
    return last;
}

} // namespace

BOOST_AUTO_TEST_SUITE(o_restoration_tests)

BOOST_AUTO_TEST_CASE(mul_div_floor)
{
    BOOST_CHECK(MulDivFloor(2331, 3333, 10000) == 776);  // 7,769,223 / 10,000
    BOOST_CHECK(MulDivFloor(776, 3, 7) == 332);          // 2,328 / 7 = 332.57
    BOOST_CHECK(MulDivFloor(7, 0, 3) == 0);
    BOOST_CHECK(MulDivFloor(0, 5, 3) == 0);
    BOOST_CHECK(MulDivFloor(10, 1, 3) == 3);
    BOOST_CHECK(MulDivFloor(11, 1, 3) == 3);
    BOOST_CHECK(MulDivFloor(12, 1, 3) == 4);
    // 10^18 x 999,999,937 / 1,000,000,000: the product does not fit in 64 bits.
    BOOST_CHECK(MulDivFloor(1'000'000'000'000'000'000, 999'999'937, 1'000'000'000) == 999'999'937'000'000'000);
    // 999,999,999,999,999,999 x 7 / 9 = 777,777,777,777,777,777 exactly.
    BOOST_CHECK(MulDivFloor(999'999'999'999'999'999, 7, 9) == 777'777'777'777'777'777);
    BOOST_CHECK(MulDivFloor(MAX_AMOUNT, 1, 1) == MAX_AMOUNT);
    BOOST_CHECK(!MulDivFloor(MAX_AMOUNT + 1, 1, 1).has_value());
    BOOST_CHECK(!MulDivFloor(MAX_AMOUNT, 2, 1).has_value());
    BOOST_CHECK(MulDivFloor(MAX_AMOUNT, 2, 2) == MAX_AMOUNT);
    // At the limit: ...667 x 3 / 2 = 4 x 10^18 and a half, rounded down to the
    // limit itself; ...668 x 3 / 2 is two units above it.
    BOOST_CHECK(MulDivFloor(2'666'666'666'666'666'667, 3, 2) == MAX_AMOUNT);
    BOOST_CHECK(!MulDivFloor(2'666'666'666'666'666'668, 3, 2).has_value());
    // The whole part alone is the limit, the remainder takes it over:
    // (3 x 10^18 + 2) x 4 / 3 = 4 x 10^18 + 2 and two thirds.
    BOOST_CHECK(MulDivFloor(3'000'000'000'000'000'000, 4, 3) == MAX_AMOUNT);
    BOOST_CHECK(!MulDivFloor(3'000'000'000'000'000'002, 4, 3).has_value());
    BOOST_CHECK(MulDivFloor(2'666'666'666'666'666'666, 3, 2) == 3'999'999'999'999'999'999);
    BOOST_CHECK(!MulDivFloor(-1, 1, 1).has_value());
    BOOST_CHECK(!MulDivFloor(1, -1, 1).has_value());
    BOOST_CHECK(!MulDivFloor(1, 1, 0).has_value());
    BOOST_CHECK(!MulDivFloor(1, 1, -1).has_value());
    BOOST_CHECK(!MulDivFloor(1, MAX_RATE_TERM + 1, 1).has_value());
    BOOST_CHECK(!MulDivFloor(1, 1, MAX_RATE_TERM + 1).has_value());
    BOOST_CHECK(MulDivFloor(5, MAX_RATE_TERM, MAX_RATE_TERM) == 5);
}

BOOST_AUTO_TEST_CASE(terms_and_budget_checks)
{
    BOOST_CHECK(CheckTerms(PlasticTerms()));
    BOOST_CHECK(CheckTerms(TreeTerms()));
    Terms t{TreeTerms()};
    t.stage_shares = {3000, 4000, 2999};
    BOOST_CHECK(!CheckTerms(t)); // shares do not add up
    t.stage_shares = {3000, 4000, 3001};
    BOOST_CHECK(!CheckTerms(t));
    t.stage_shares = {10000, 0};
    BOOST_CHECK(!CheckTerms(t)); // an empty stage
    t.stage_shares = {11000, -1000};
    BOOST_CHECK(!CheckTerms(t));
    t.stage_shares = {};
    BOOST_CHECK(!CheckTerms(t));
    t.stage_shares.assign(16, 625);
    BOOST_CHECK(CheckTerms(t));
    t.stage_shares.assign(17, 588);
    t.stage_shares[0] = 592; // 592 + 16 x 588 = 10,000, but 17 stages
    BOOST_CHECK(!CheckTerms(t));
    t = TreeTerms();
    t.price_per_unit = 0;
    BOOST_CHECK(!CheckTerms(t));
    t.price_per_unit = MAX_PRICE;
    BOOST_CHECK(CheckTerms(t));
    t.price_per_unit = MAX_PRICE + 1;
    BOOST_CHECK(!CheckTerms(t));
    t = TreeTerms();
    t.validation_points = 0;
    BOOST_CHECK(!CheckTerms(t));
    // One confirmation alone is never enough: two points at least.
    t.validation_points = 1;
    BOOST_CHECK(!CheckTerms(t));
    BOOST_CHECK_EQUAL(MIN_VALIDATION_POINTS, 2);
    t.validation_points = MIN_VALIDATION_POINTS;
    BOOST_CHECK(CheckTerms(t));
    t.validation_points = 3;
    BOOST_CHECK(CheckTerms(t));
    t.validation_points = MAX_VALIDATION_POINTS;
    BOOST_CHECK(CheckTerms(t));
    t.validation_points = MAX_VALIDATION_POINTS + 1;
    BOOST_CHECK(!CheckTerms(t));

    Budget b{MakeBudget(PLASTIC, 100)};
    BOOST_CHECK(CheckBudget(b));
    b.reserved = 60;
    b.restored = 40;
    BOOST_CHECK(CheckBudget(b));
    b.restored = 41;
    BOOST_CHECK(!CheckBudget(b));
    b.restored = -1;
    BOOST_CHECK(!CheckBudget(b));
    b = MakeBudget(PLASTIC, 100);
    b.reserved = 101;
    BOOST_CHECK(!CheckBudget(b));
    b.reserved = -1;
    BOOST_CHECK(!CheckBudget(b));
    BOOST_CHECK(!CheckBudget(MakeBudget(PLASTIC, -1)));
    BOOST_CHECK(CheckBudget(MakeBudget(PLASTIC, MAX_CAP)));
    BOOST_CHECK(!CheckBudget(MakeBudget(PLASTIC, MAX_CAP + 1)));
}

BOOST_AUTO_TEST_CASE(nothing_is_paid_before_the_last_confirmation)
{
    // 10,000 kg of plastic at 10.00 per kg, performer born in the OUSD lane.
    Budget b{MakeBudget(PLASTIC, 1'000'000)};
    Contract c;
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 10000, 1000, 9000, c) == Result::OK);
    // Accepted: a reservation, no coin.
    BOOST_CHECK_EQUAL(b.reserved, 10000);
    BOOST_CHECK_EQUAL(b.restored, 0);
    BOOST_CHECK_EQUAL(c.paid, 0);
    BOOST_CHECK_EQUAL(c.paid_reference, 0);
    BOOST_CHECK(c.state == State::OPEN);
    BOOST_CHECK_EQUAL(c.birth_currency, "OUSD");
    BOOST_REQUIRE_EQUAL(c.confirmed.size(), 3U);

    BOOST_REQUIRE(SubmitClaim(c, 10000, 2000) == Result::OK);
    BOOST_CHECK_EQUAL(c.paid, 0);

    // Two of three points confirm: still nothing.
    Outcome o{Validate(c, b, 0, true, 10000, ONE, 2100)};
    BOOST_CHECK(o.result == Result::OK && !o.settled && !o.paid);
    BOOST_CHECK_EQUAL(o.amount, 0);
    o = Validate(c, b, 2, true, 10000, ONE, 2200);
    BOOST_CHECK(o.result == Result::OK && !o.settled && !o.paid);
    BOOST_CHECK_EQUAL(c.paid, 0);
    BOOST_CHECK(c.state == State::OPEN);

    // The third confirms: 10,000 kg x 10.00 = 100,000.00.
    o = Validate(c, b, 1, true, 10000, ONE, 2300);
    BOOST_CHECK(o.result == Result::OK && o.settled && o.paid);
    BOOST_CHECK_EQUAL(o.verified, 10000);
    BOOST_CHECK_EQUAL(o.amount_reference, 10'000'000);
    BOOST_CHECK_EQUAL(o.amount, 10'000'000);
    BOOST_CHECK_EQUAL(c.paid, 10'000'000);
    BOOST_CHECK_EQUAL(c.paid_reference, 10'000'000);
    BOOST_CHECK(c.state == State::COMPLETED);
    BOOST_CHECK_EQUAL(c.last_verified, 10000);
    BOOST_CHECK_EQUAL(b.reserved, 0);
    BOOST_CHECK_EQUAL(b.restored, 10000);

    // A completed contract takes no more events.
    const Contract done{c};
    BOOST_CHECK(SubmitClaim(c, 1, 2400) == Result::NOT_OPEN);
    BOOST_CHECK(Validate(c, b, 0, true, 1, ONE, 2400).result == Result::NOT_OPEN);
    BOOST_CHECK(Expire(c, b, 9000) == Result::NOT_OPEN);
    BOOST_CHECK(c == done);
}

BOOST_AUTO_TEST_CASE(one_price_for_every_country_paid_in_the_birth_currency)
{
    // The same work by two performers, one born in the OUSD lane and one in
    // the OMXN lane. The price is the same; each is paid in the birth
    // currency at the rate of the day. The rates are examples.
    Budget b{MakeBudget(PLASTIC, 1'000'000)};
    Contract usd, mxn;
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 10000, 1000, 9000, usd) == Result::OK);
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OMXN", 10000, 1000, 9000, mxn) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(usd, 10000, 2000) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(mxn, 10000, 2000) == Result::OK);
    const Outcome a{ConfirmAll(usd, b, 10000, Rate{1, 1}, 2100)};
    const Outcome m{ConfirmAll(mxn, b, 10000, Rate{17, 2}, 2100)};
    BOOST_CHECK(a.paid && m.paid);
    // The same price for both...
    BOOST_CHECK_EQUAL(a.amount_reference, 10'000'000);
    BOOST_CHECK_EQUAL(m.amount_reference, 10'000'000);
    // ...and a different number of coins, each in its own currency.
    BOOST_CHECK_EQUAL(a.amount, 10'000'000);
    BOOST_CHECK_EQUAL(m.amount, 85'000'000);
    BOOST_CHECK_EQUAL(usd.birth_currency, "OUSD");
    BOOST_CHECK_EQUAL(mxn.birth_currency, "OMXN");
    BOOST_CHECK_EQUAL(mxn.paid, 85'000'000);
    BOOST_CHECK_EQUAL(mxn.paid_reference, 10'000'000);
    BOOST_CHECK_EQUAL(b.restored, 20000);
}

BOOST_AUTO_TEST_CASE(a_contract_paid_in_three_stages)
{
    // 1,000 trees at 18.00 per tree: 30% at planting, 40% at 12 months, 30% at 24 months.
    Budget b{MakeBudget(TREES, 50000)};
    Contract c;
    BOOST_REQUIRE(Accept(b, TreeTerms(), "OEUR", 1000, 1000, 90000, c) == Result::OK);

    // Planting: 1,000 trees. 1,000 x 18.00 x 30% = 5,400.00.
    BOOST_REQUIRE(SubmitClaim(c, 1000, 2000) == Result::OK);
    Outcome o{ConfirmAll(c, b, 1000, ONE, 2100)};
    BOOST_CHECK(o.paid);
    BOOST_CHECK_EQUAL(o.amount, 540'000);
    BOOST_CHECK_EQUAL(c.stage, 1);
    BOOST_CHECK(c.state == State::OPEN);
    BOOST_CHECK_EQUAL(b.reserved, 1000); // still reserved
    BOOST_CHECK_EQUAL(b.restored, 0);
    BOOST_CHECK(!c.claim_open);

    // 12 months: 900 alive. 900 x 18.00 x 40% = 6,480.00.
    BOOST_REQUIRE(SubmitClaim(c, 900, 30000) == Result::OK);
    o = ConfirmAll(c, b, 900, ONE, 30100);
    BOOST_CHECK_EQUAL(o.amount, 648'000);
    BOOST_CHECK_EQUAL(c.stage, 2);
    BOOST_CHECK_EQUAL(b.restored, 0);

    // 24 months: 850 alive. 850 x 18.00 x 30% = 4,590.00.
    BOOST_REQUIRE(SubmitClaim(c, 850, 60000) == Result::OK);
    o = ConfirmAll(c, b, 850, ONE, 60100);
    BOOST_CHECK_EQUAL(o.amount, 459'000);
    BOOST_CHECK(c.state == State::COMPLETED);
    BOOST_CHECK_EQUAL(c.paid, 540'000 + 648'000 + 459'000);
    // The reservation leaves the budget; what is counted as restored is the
    // quantity verified at the last stage.
    BOOST_CHECK_EQUAL(b.reserved, 0);
    BOOST_CHECK_EQUAL(b.restored, 850);
}

BOOST_AUTO_TEST_CASE(rounding_is_down_twice)
{
    // 7 units at 3.33, one of three stages at 33.33%:
    // 2,331 x 3,333 / 10,000 = 776.9 -> 776; at a rate of 3 / 7: 332.57 -> 332.
    Terms t;
    t.category = PLASTIC;
    t.price_per_unit = 333;
    t.stage_shares = {3333, 3333, 3334};
    t.validation_points = 2;
    Budget b{MakeBudget(PLASTIC, 100)};
    Contract c;
    BOOST_REQUIRE(Accept(b, t, "OVES", 7, 10, 1000, c) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(c, 7, 20) == Result::OK);
    Outcome o{ConfirmAll(c, b, 7, Rate{3, 7}, 30)};
    BOOST_CHECK(o.paid);
    BOOST_CHECK_EQUAL(o.amount_reference, 776);
    BOOST_CHECK_EQUAL(o.amount, 332);
    BOOST_REQUIRE(SubmitClaim(c, 7, 40) == Result::OK);
    o = ConfirmAll(c, b, 7, Rate{3, 7}, 50);
    BOOST_CHECK_EQUAL(o.amount_reference, 776);
    // Last stage, 33.34%: 2,331 x 3,334 / 10,000 = 777.1 -> 777; x 3 / 7 = 333.
    BOOST_REQUIRE(SubmitClaim(c, 7, 60) == Result::OK);
    o = ConfirmAll(c, b, 7, Rate{3, 7}, 70);
    BOOST_CHECK_EQUAL(o.amount_reference, 777);
    BOOST_CHECK_EQUAL(o.amount, 333);
    // Paid in total: 2,329 of a price of 2,331 (each stage rounds down).
    BOOST_CHECK_EQUAL(c.paid_reference, 2329);
    BOOST_CHECK_EQUAL(c.paid, 332 + 332 + 333);
    // A payment may round down to nothing: 1 unit at 0.01, rate 1 / 2.
    t.price_per_unit = 1;
    t.stage_shares = {10000};
    Contract tiny;
    BOOST_REQUIRE(Accept(b, t, "OVES", 1, 10, 1000, tiny) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(tiny, 1, 20) == Result::OK);
    o = ConfirmAll(tiny, b, 1, Rate{1, 2}, 30);
    BOOST_CHECK(o.paid);
    BOOST_CHECK_EQUAL(o.amount_reference, 1);
    BOOST_CHECK_EQUAL(o.amount, 0);
}

BOOST_AUTO_TEST_CASE(the_lowest_confirmed_quantity_is_paid)
{
    Budget b{MakeBudget(PLASTIC, 1'000'000)};
    Contract c;
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 10000, 1000, 9000, c) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(c, 10000, 2000) == Result::OK);
    BOOST_REQUIRE(Validate(c, b, 0, true, 10000, ONE, 2100).result == Result::OK);
    BOOST_REQUIRE(Validate(c, b, 1, true, 9200, ONE, 2100).result == Result::OK);
    const Outcome o{Validate(c, b, 2, true, 9800, ONE, 2100)};
    BOOST_CHECK(o.paid);
    BOOST_CHECK_EQUAL(o.verified, 9200);
    BOOST_CHECK_EQUAL(o.amount, 9'200'000);
    BOOST_CHECK_EQUAL(b.restored, 9200);
    BOOST_CHECK_EQUAL(b.reserved, 0);

    // The lowest may be the last to answer.
    Contract d;
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 500, 1000, 9000, d) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(d, 500, 2000) == Result::OK);
    BOOST_REQUIRE(Validate(d, b, 2, true, 500, ONE, 2100).result == Result::OK);
    BOOST_REQUIRE(Validate(d, b, 1, true, 480, ONE, 2100).result == Result::OK);
    BOOST_CHECK_EQUAL(Validate(d, b, 0, true, 1, ONE, 2100).verified, 1);
    BOOST_CHECK_EQUAL(d.paid, 1000);

    // A point may not confirm more than was claimed, nor nothing.
    Contract e;
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 500, 1000, 9000, e) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(e, 400, 2000) == Result::OK);
    const Contract before{e};
    BOOST_CHECK(Validate(e, b, 0, true, 401, ONE, 2100).result == Result::BAD_QUANTITY);
    BOOST_CHECK(Validate(e, b, 0, true, 0, ONE, 2100).result == Result::BAD_QUANTITY);
    BOOST_CHECK(Validate(e, b, 0, true, -5, ONE, 2100).result == Result::BAD_QUANTITY);
    BOOST_CHECK(e == before);
    BOOST_CHECK(Validate(e, b, 0, true, 400, ONE, 2100).result == Result::OK);
}

BOOST_AUTO_TEST_CASE(a_refused_claim_pays_nothing_and_can_be_made_again)
{
    Budget b{MakeBudget(PLASTIC, 1'000'000)};
    Contract c;
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 10000, 1000, 9000, c) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(c, 10000, 2000) == Result::OK);
    BOOST_REQUIRE(Validate(c, b, 0, true, 10000, ONE, 2100).result == Result::OK);
    BOOST_REQUIRE(Validate(c, b, 1, true, 10000, ONE, 2100).result == Result::OK);
    // The third point refuses: the claim is closed, nothing is paid.
    Outcome o{Validate(c, b, 2, false, 0, ONE, 2200)};
    BOOST_CHECK(o.result == Result::OK && o.settled && !o.paid);
    BOOST_CHECK_EQUAL(o.amount, 0);
    BOOST_CHECK_EQUAL(c.paid, 0);
    BOOST_CHECK(!c.claim_open);
    BOOST_CHECK(c.state == State::OPEN);
    BOOST_CHECK_EQUAL(c.stage, 0);
    BOOST_CHECK_EQUAL(b.reserved, 10000); // the reservation stays for the retry
    for (Quantity q : c.confirmed) BOOST_CHECK_EQUAL(q, NO_ANSWER);
    BOOST_CHECK(Validate(c, b, 0, true, 10000, ONE, 2300).result == Result::NO_CLAIM);

    // A refusal by the first point to answer is enough.
    BOOST_REQUIRE(SubmitClaim(c, 10000, 2400) == Result::OK);
    o = Validate(c, b, 1, false, 0, ONE, 2500);
    BOOST_CHECK(o.settled && !o.paid);

    // Made again for less, and confirmed by all: paid.
    BOOST_REQUIRE(SubmitClaim(c, 8000, 3000) == Result::OK);
    o = ConfirmAll(c, b, 8000, ONE, 3100);
    BOOST_CHECK(o.paid);
    BOOST_CHECK_EQUAL(o.amount, 8'000'000);
    BOOST_CHECK_EQUAL(b.restored, 8000);
    BOOST_CHECK_EQUAL(b.reserved, 0);
}

BOOST_AUTO_TEST_CASE(the_budget_cap_is_never_passed)
{
    // 25,000 kg to remove in this category.
    Budget b{MakeBudget(PLASTIC, 25000)};
    Contract a, c2, c3, c4;
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 10000, 1000, 9000, a) == Result::OK);
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 10000, 1000, 5000, c2) == Result::OK);
    const Budget before{b};
    BOOST_CHECK(Accept(b, PlasticTerms(), "OUSD", 5001, 1000, 9000, c3) == Result::OVER_BUDGET);
    BOOST_CHECK(b == before);
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 5000, 1000, 9000, c3) == Result::OK);
    BOOST_CHECK_EQUAL(b.reserved, 25000);
    BOOST_CHECK(Accept(b, PlasticTerms(), "OUSD", 1, 1000, 9000, c4) == Result::OVER_BUDGET);

    // The second contract expires: its 10,000 kg return to the budget.
    BOOST_CHECK(Expire(c2, b, 4999) == Result::NOT_DUE);
    BOOST_REQUIRE(Expire(c2, b, 5000) == Result::OK);
    BOOST_CHECK(c2.state == State::EXPIRED);
    BOOST_CHECK_EQUAL(b.reserved, 15000);

    // The first completes with 9,500 kg verified.
    BOOST_REQUIRE(SubmitClaim(a, 10000, 6000) == Result::OK);
    BOOST_CHECK(ConfirmAll(a, b, 9500, ONE, 6100).paid);
    BOOST_CHECK_EQUAL(b.reserved, 5000);
    BOOST_CHECK_EQUAL(b.restored, 9500);
    // Room left: 25,000 - 5,000 - 9,500 = 10,500.
    BOOST_CHECK(Accept(b, PlasticTerms(), "OUSD", 10501, 6200, 9000, c4) == Result::OVER_BUDGET);
    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 10500, 6200, 9000, c4) == Result::OK);
    BOOST_CHECK(CheckBudget(b));
    BOOST_CHECK_EQUAL(b.reserved + b.restored, 25000);
}

BOOST_AUTO_TEST_CASE(deadline_and_expiry)
{
    Budget b{MakeBudget(TREES, 50000)};
    Contract c;
    BOOST_REQUIRE(Accept(b, TreeTerms(), "OEUR", 1000, 1000, 5000, c) == Result::OK);
    // The first stage is paid, then the performer stops.
    BOOST_REQUIRE(SubmitClaim(c, 1000, 2000) == Result::OK);
    BOOST_CHECK(ConfirmAll(c, b, 1000, ONE, 2100).paid);
    BOOST_REQUIRE(SubmitClaim(c, 900, 4000) == Result::OK);
    BOOST_REQUIRE(Validate(c, b, 0, true, 900, ONE, 4100).result == Result::OK);

    // At the deadline second, nothing more is accepted on the contract.
    const Contract before{c};
    BOOST_CHECK(Validate(c, b, 1, true, 900, ONE, 5000).result == Result::PAST_DEADLINE);
    BOOST_CHECK(Validate(c, b, 1, true, 900, ONE, 4999 + 2).result == Result::PAST_DEADLINE);
    BOOST_CHECK(c == before);
    BOOST_CHECK(Expire(c, b, 4999) == Result::NOT_DUE);
    BOOST_REQUIRE(Expire(c, b, 5000) == Result::OK);
    BOOST_CHECK(c.state == State::EXPIRED);
    BOOST_CHECK(!c.claim_open);
    // The reservation leaves; nothing is counted as restored; the first
    // stage stays paid, and the 300 trees it paid for (30% of 1,000) do not
    // return to the budget (rule P12).
    BOOST_CHECK_EQUAL(b.reserved, 0);
    BOOST_CHECK_EQUAL(b.restored, 0);
    BOOST_CHECK_EQUAL(b.paid_not_restored, 300);
    BOOST_CHECK_EQUAL(c.paid, 540'000);
    BOOST_CHECK(Expire(c, b, 6000) == Result::NOT_OPEN);
    BOOST_CHECK(SubmitClaim(c, 900, 6000) == Result::NOT_OPEN);

    // A claim cannot be made at the deadline second either; one second before, it can.
    Contract d;
    BOOST_REQUIRE(Accept(b, TreeTerms(), "OEUR", 10, 1000, 5000, d) == Result::OK);
    BOOST_CHECK(SubmitClaim(d, 10, 5000) == Result::PAST_DEADLINE);
    BOOST_CHECK(SubmitClaim(d, 10, 4999) == Result::OK);
    BOOST_CHECK(Validate(d, b, 0, true, 10, ONE, 4999).result == Result::OK);
}

BOOST_AUTO_TEST_CASE(refused_events_change_nothing)
{
    Budget b{MakeBudget(PLASTIC, 1'000'000)};
    Budget other{MakeBudget(TREES, 1'000'000)};
    Contract c;
    const Budget b0{b};

    Terms bad{PlasticTerms()};
    bad.stage_shares = {9999};
    BOOST_CHECK(Accept(b, bad, "OUSD", 10, 1000, 9000, c) == Result::BAD_TERMS);
    Budget broken{b};
    broken.reserved = -1;
    BOOST_CHECK(Accept(broken, PlasticTerms(), "OUSD", 10, 1000, 9000, c) == Result::BAD_BUDGET);
    BOOST_CHECK(Accept(other, PlasticTerms(), "OUSD", 10, 1000, 9000, c) == Result::WRONG_BUDGET);
    BOOST_CHECK(Accept(b, PlasticTerms(), "", 10, 1000, 9000, c) == Result::BAD_CURRENCY);
    BOOST_CHECK(Accept(b, PlasticTerms(), "OUSD", 0, 1000, 9000, c) == Result::BAD_QUANTITY);
    BOOST_CHECK(Accept(b, PlasticTerms(), "OUSD", MAX_QUANTITY + 1, 1000, 9000, c) == Result::BAD_QUANTITY);
    BOOST_CHECK(Accept(b, PlasticTerms(), "OUSD", 10, 1000, 1000, c) == Result::BAD_TIME);
    BOOST_CHECK(Accept(b, PlasticTerms(), "OUSD", 10, -1, 1000, c) == Result::BAD_TIME);
    BOOST_CHECK(Accept(b, PlasticTerms(), "OUSD", 10, 1000, MAX_TIME + 1, c) == Result::BAD_TIME);
    BOOST_CHECK(b == b0);
    BOOST_CHECK(c == Contract{});

    BOOST_REQUIRE(Accept(b, PlasticTerms(), "OUSD", 10000, 1000, 9000, c) == Result::OK);
    Contract before{c};
    BOOST_CHECK(SubmitClaim(c, 0, 2000) == Result::BAD_QUANTITY);
    BOOST_CHECK(SubmitClaim(c, 10001, 2000) == Result::BAD_QUANTITY); // more than the goal
    BOOST_CHECK(SubmitClaim(c, 10, 999) == Result::OUT_OF_ORDER);
    BOOST_CHECK(SubmitClaim(c, 10, -1) == Result::BAD_TIME);
    BOOST_CHECK(Validate(c, b, 0, true, 10, ONE, 2000).result == Result::NO_CLAIM);
    BOOST_CHECK(c == before);

    BOOST_REQUIRE(SubmitClaim(c, 10000, 2000) == Result::OK);
    BOOST_REQUIRE(Validate(c, b, 1, true, 10000, ONE, 2100).result == Result::OK);
    before = c;
    const Budget b1{b};
    BOOST_CHECK(SubmitClaim(c, 10, 2200) == Result::CLAIM_PENDING);
    BOOST_CHECK(Validate(c, b, 1, true, 10000, ONE, 2200).result == Result::ALREADY_ANSWERED);
    BOOST_CHECK(Validate(c, b, 1, false, 0, ONE, 2200).result == Result::ALREADY_ANSWERED);
    BOOST_CHECK(Validate(c, b, 3, true, 10000, ONE, 2200).result == Result::BAD_POINT);
    BOOST_CHECK(Validate(c, b, -1, true, 10000, ONE, 2200).result == Result::BAD_POINT);
    BOOST_CHECK(Validate(c, b, 0, true, 10000, ONE, 2099).result == Result::OUT_OF_ORDER);
    BOOST_CHECK(Validate(c, b, 0, true, 10000, ONE, MAX_TIME + 1).result == Result::BAD_TIME);
    BOOST_CHECK(Validate(c, other, 0, true, 10000, ONE, 2200).result == Result::WRONG_BUDGET);
    BOOST_CHECK(Validate(c, b, 0, true, 10000, Rate{0, 1}, 2200).result == Result::BAD_RATE);
    BOOST_CHECK(Validate(c, b, 0, true, 10000, Rate{1, 0}, 2200).result == Result::BAD_RATE);
    BOOST_CHECK(Validate(c, b, 0, true, 10000, Rate{-1, 1}, 2200).result == Result::BAD_RATE);
    BOOST_CHECK(Validate(c, b, 0, true, 10000, Rate{MAX_RATE_TERM + 1, 1}, 2200).result == Result::BAD_RATE);
    BOOST_CHECK(Validate(c, b, 0, true, 10000, Rate{1, MAX_RATE_TERM + 1}, 2200).result == Result::BAD_RATE);
    BOOST_CHECK(Validate(c, b, 0, false, 0, Rate{0, 1}, 2200).result == Result::BAD_RATE);
    // A budget that does not hold this contract's reservation.
    Budget short_budget{b};
    short_budget.reserved = 9999;
    BOOST_CHECK(Validate(c, short_budget, 0, true, 10000, ONE, 2200).result == Result::BAD_BUDGET);
    BOOST_CHECK(Expire(c, short_budget, 9000) == Result::BAD_BUDGET);
    BOOST_CHECK(Expire(c, other, 9000) == Result::WRONG_BUDGET);
    BOOST_CHECK(Expire(c, b, 2099) == Result::OUT_OF_ORDER);
    BOOST_CHECK(Expire(c, b, -1) == Result::BAD_TIME);
    BOOST_CHECK(Expire(c, b, 8999) == Result::NOT_DUE);
    BOOST_CHECK(c == before);
    BOOST_CHECK(b == b1);
}

BOOST_AUTO_TEST_CASE(an_amount_too_large_is_refused_whole)
{
    // The largest quantity at the largest price is 10^18 of the reference;
    // at a rate of 5 it would pass the limit of 4 x 10^18.
    Terms t;
    t.category = PLASTIC;
    t.price_per_unit = MAX_PRICE;
    t.stage_shares = {5000, 5000};
    t.validation_points = 2;
    Budget b{MakeBudget(PLASTIC, MAX_CAP)};
    Contract c;
    BOOST_REQUIRE(Accept(b, t, "OUSD", MAX_QUANTITY, 10, 1000, c) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(c, MAX_QUANTITY, 20) == Result::OK);
    // The first point confirms; the payment is computed when the second answers.
    BOOST_REQUIRE(Validate(c, b, 0, true, MAX_QUANTITY, Rate{9, 1}, 25).result == Result::OK);
    const Contract before{c};
    const Budget budget_before{b};
    // Stage 1 is 5 x 10^17 of the reference; x 9 = 4.5 x 10^18: refused.
    BOOST_CHECK(Validate(c, b, 1, true, MAX_QUANTITY, Rate{9, 1}, 30).result == Result::AMOUNT_TOO_LARGE);
    BOOST_CHECK(c == before);
    BOOST_CHECK(b == budget_before);
    // x 8 = 4 x 10^18 exactly: accepted.
    Outcome o{Validate(c, b, 1, true, MAX_QUANTITY, Rate{8, 1}, 30)};
    BOOST_CHECK(o.paid);
    BOOST_CHECK_EQUAL(o.amount_reference, 500'000'000'000'000'000);
    BOOST_CHECK_EQUAL(o.amount, MAX_AMOUNT);
    // The second stage would take the contract's total past the limit, even by one unit.
    BOOST_REQUIRE(SubmitClaim(c, MAX_QUANTITY, 40) == Result::OK);
    BOOST_REQUIRE(Validate(c, b, 0, true, 1, Rate{1, 500000}, 45).result == Result::OK);
    const Contract before2{c};
    BOOST_CHECK(Validate(c, b, 1, true, 1, Rate{1, 500000}, 50).result == Result::AMOUNT_TOO_LARGE);
    BOOST_CHECK(c == before2);
    // 1 unit x 10,000.00 x 50% = 500,000 of the reference; at 1 / 500,001 it rounds to nothing: accepted.
    o = Validate(c, b, 1, true, 1, Rate{1, 500001}, 50);
    BOOST_CHECK(o.paid);
    BOOST_CHECK_EQUAL(o.amount, 0);
    BOOST_CHECK(c.state == State::COMPLETED);
    BOOST_CHECK_EQUAL(b.restored, 1);
}

BOOST_AUTO_TEST_CASE(many_contracts_keep_the_books_balanced)
{
    // Forty contracts on one budget, driven by a fixed sequence of numbers:
    // claims, confirmations, refusals, expiries. After every event the budget
    // must equal what the contracts say, and the coins to create must equal
    // the payments of the outcomes.
    uint64_t seed{20261212};
    auto next = [&seed](uint64_t n) { seed = seed * 6364136223846793005ULL + 1442695040888963407ULL; return (seed >> 33) % n; };
    Budget b{MakeBudget(TREES, 60000)};
    std::vector<Contract> contracts;
    Units created{0};
    int paid_stages{0}, refused_claims{0}, expired{0}, completed{0};
    for (int64_t time = 100; time < 60100; time += 20) {
        const uint64_t what{next(10)};
        if (what == 0 && contracts.size() < 40) {
            Contract c;
            const Result r{Accept(b, TreeTerms(), next(2) ? "OEUR" : "OMXN", static_cast<Quantity>(next(4000) + 1), time, time + 8000, c)};
            if (r == Result::OK) contracts.push_back(c); else BOOST_REQUIRE(r == Result::OVER_BUDGET);
        } else if (!contracts.empty()) {
            Contract& c{contracts[next(contracts.size())]};
            if (c.state == State::OPEN && time >= c.deadline) {
                BOOST_REQUIRE(Expire(c, b, time) == Result::OK);
                ++expired;
            } else if (c.state == State::OPEN && !c.claim_open) {
                BOOST_REQUIRE(SubmitClaim(c, static_cast<Quantity>(next(c.quantity) + 1), time) == Result::OK);
            } else if (c.state == State::OPEN) {
                int point{0};
                while (c.confirmed[point] != NO_ANSWER) ++point;
                const bool accept{next(12) != 0};
                const Rate rate{static_cast<int64_t>(next(40) + 1), static_cast<int64_t>(next(7) + 1)};
                const Outcome o{Validate(c, b, point, accept, static_cast<Quantity>(next(c.claimed) + 1), rate, time)};
                BOOST_REQUIRE(o.result == Result::OK);
                created += o.amount;
                if (o.paid) ++paid_stages;
                if (o.settled && !o.paid) ++refused_claims;
                if (c.state == State::COMPLETED) ++completed;
            }
        }
        // The books.
        Quantity reserved{0}, restored{0}, paid_not_restored{0};
        Units paid{0}, paid_reference{0};
        for (const Contract& c : contracts) {
            const Quantity paid_for{(c.paid_units + 9999) / 10000};
            BOOST_REQUIRE(paid_for <= c.quantity);
            if (c.state == State::OPEN) reserved += c.quantity;
            if (c.state == State::COMPLETED) {
                restored += c.last_verified;
                paid_not_restored += std::max<Quantity>(0, paid_for - c.last_verified);
            }
            if (c.state == State::EXPIRED) paid_not_restored += paid_for;
            paid += c.paid;
            paid_reference += c.paid_reference;
        }
        BOOST_REQUIRE_EQUAL(b.reserved, reserved);
        BOOST_REQUIRE_EQUAL(b.restored, restored);
        BOOST_REQUIRE_EQUAL(b.paid_not_restored, paid_not_restored);
        // The payments of the category never pass its cap at the price.
        BOOST_REQUIRE(paid_reference <= b.cap * TreeTerms().price_per_unit);
        BOOST_REQUIRE_EQUAL(created, paid);
        BOOST_REQUIRE(CheckBudget(b));
    }
    // The sequence reached every path.
    BOOST_CHECK(paid_stages > 20);
    BOOST_CHECK(refused_claims > 0);
    BOOST_CHECK(expired > 0);
    BOOST_CHECK(completed > 0);
    BOOST_CHECK(created > 0);
}

// A budget is a cap: whatever the contracts do, the payments of a category
// never exceed its cap at the price of the contracts. (Two-model review, 13
// December 2026: a contract that ended after being paid in part gave its whole
// reservation back, so the same budget could be paid for again without end.)

// The first stage is paid, then the contract is left to expire, again and again.
BOOST_AUTO_TEST_CASE(a_budget_is_not_paid_twice_through_expired_contracts)
{
    const Quantity cap{1000};
    Budget b{MakeBudget(TREES, cap)};
    Units paid_reference{0};
    int contracts{0};
    for (int64_t time = 1000; time < 1000 + 60 * 10000; time += 10000) {
        Contract c;
        Quantity q{cap};
        Result r{Result::OVER_BUDGET};
        while (q > 0 && (r = Accept(b, TreeTerms(), "OEUR", q, time, time + 5000, c)) == Result::OVER_BUDGET) q = q * 7 / 10;
        if (q == 0) break;
        BOOST_REQUIRE(r == Result::OK);
        ++contracts;
        BOOST_REQUIRE(SubmitClaim(c, q, time + 100) == Result::OK);
        BOOST_REQUIRE(ConfirmAll(c, b, q, ONE, time + 200).paid); // 30% of the price
        BOOST_REQUIRE(Expire(c, b, time + 5000) == Result::OK);
        paid_reference += c.paid_reference;
        BOOST_REQUIRE(CheckBudget(b));
    }
    BOOST_CHECK(contracts >= 2);
    BOOST_CHECK_MESSAGE(paid_reference <= cap * TreeTerms().price_per_unit,
                        "paid " << paid_reference << " for a budget worth " << cap * TreeTerms().price_per_unit << " over " << contracts << " contracts");
}

// Two stages are paid in full, then the last one is verified for one tree:
// the contract is complete with one tree restored.
BOOST_AUTO_TEST_CASE(a_budget_is_not_paid_twice_through_contracts_that_end_small)
{
    const Quantity cap{1000};
    Budget b{MakeBudget(TREES, cap)};
    Units paid_reference{0};
    int contracts{0};
    for (int64_t time = 1000; time < 1000 + 60 * 10000; time += 10000) {
        Contract c;
        Quantity q{cap};
        Result r{Result::OVER_BUDGET};
        while (q > 0 && (r = Accept(b, TreeTerms(), "OEUR", q, time, time + 5000, c)) == Result::OVER_BUDGET) q = q * 7 / 10;
        if (q == 0) break;
        BOOST_REQUIRE(r == Result::OK);
        ++contracts;
        for (int stage = 0; stage < 3; ++stage) {
            const Quantity claim{stage < 2 ? q : 1};
            BOOST_REQUIRE(SubmitClaim(c, claim, time + 100 + stage * 100) == Result::OK);
            BOOST_REQUIRE(ConfirmAll(c, b, claim, ONE, time + 150 + stage * 100).paid);
        }
        BOOST_REQUIRE(c.state == State::COMPLETED);
        paid_reference += c.paid_reference;
        BOOST_REQUIRE(CheckBudget(b));
    }
    BOOST_CHECK(contracts >= 2);
    BOOST_CHECK_MESSAGE(paid_reference <= cap * TreeTerms().price_per_unit,
                        "paid " << paid_reference << " for a budget worth " << cap * TreeTerms().price_per_unit << " over " << contracts << " contracts");
}

// The figures of rule P12, stage by stage.
BOOST_AUTO_TEST_CASE(what_a_closed_contract_takes_from_the_budget)
{
    // Expired after the first stage (30%) verified for 1,000 trees: 300 trees
    // of the budget are paid for; the other 700 return.
    Budget b{MakeBudget(TREES, 50000)};
    Contract c;
    BOOST_REQUIRE(Accept(b, TreeTerms(), "OEUR", 1000, 1000, 5000, c) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(c, 1000, 2000) == Result::OK);
    BOOST_REQUIRE(ConfirmAll(c, b, 1000, ONE, 2100).paid);
    BOOST_CHECK_EQUAL(c.paid_units, 1000 * 3000);
    BOOST_CHECK_EQUAL(b.paid_not_restored, 0); // nothing moves while the contract is open
    BOOST_REQUIRE(Expire(c, b, 5000) == Result::OK);
    BOOST_CHECK_EQUAL(b.reserved, 0);
    BOOST_CHECK_EQUAL(b.restored, 0);
    BOOST_CHECK_EQUAL(b.paid_not_restored, 300);

    // Expired with nothing paid: everything returns.
    Contract idle;
    BOOST_REQUIRE(Accept(b, TreeTerms(), "OEUR", 500, 6000, 7000, idle) == Result::OK);
    BOOST_REQUIRE(Expire(idle, b, 7000) == Result::OK);
    BOOST_CHECK_EQUAL(b.reserved, 0);
    BOOST_CHECK_EQUAL(b.paid_not_restored, 300);

    // Complete, every stage verified in full: 1,000 restored, nothing more.
    Contract full;
    BOOST_REQUIRE(Accept(b, TreeTerms(), "OEUR", 1000, 8000, 9000, full) == Result::OK);
    for (int stage = 0; stage < 3; ++stage) {
        BOOST_REQUIRE(SubmitClaim(full, 1000, 8100 + stage * 10) == Result::OK);
        BOOST_REQUIRE(ConfirmAll(full, b, 1000, ONE, 8105 + stage * 10).paid);
    }
    BOOST_CHECK_EQUAL(full.paid_units, 1000 * 10000);
    BOOST_CHECK_EQUAL(b.restored, 1000);
    BOOST_CHECK_EQUAL(b.paid_not_restored, 300);

    // Complete, verified 1,000 then 1,000 then 400: 400 restored; 30% + 40% of
    // 1,000 and 30% of 400 were paid for, 820 trees, of which 420 not restored.
    Contract small;
    BOOST_REQUIRE(Accept(b, TreeTerms(), "OEUR", 1000, 10000, 11000, small) == Result::OK);
    const Quantity claims[3]{1000, 1000, 400};
    for (int stage = 0; stage < 3; ++stage) {
        BOOST_REQUIRE(SubmitClaim(small, claims[stage], 10100 + stage * 10) == Result::OK);
        BOOST_REQUIRE(ConfirmAll(small, b, claims[stage], ONE, 10105 + stage * 10).paid);
    }
    BOOST_CHECK_EQUAL(small.paid_units, 1000 * 3000 + 1000 * 4000 + 400 * 3000);
    BOOST_CHECK_EQUAL(b.restored, 1400);
    BOOST_CHECK_EQUAL(b.paid_not_restored, 300 + 420);

    // Complete, verified 400 then 400 then 1,000: 1,000 restored, more than the
    // 580 paid for; nothing is added.
    Contract late;
    BOOST_REQUIRE(Accept(b, TreeTerms(), "OEUR", 1000, 12000, 13000, late) == Result::OK);
    const Quantity late_claims[3]{400, 400, 1000};
    for (int stage = 0; stage < 3; ++stage) {
        BOOST_REQUIRE(SubmitClaim(late, late_claims[stage], 12100 + stage * 10) == Result::OK);
        BOOST_REQUIRE(ConfirmAll(late, b, late_claims[stage], ONE, 12105 + stage * 10).paid);
    }
    BOOST_CHECK_EQUAL(b.restored, 2400);
    BOOST_CHECK_EQUAL(b.paid_not_restored, 720);
    BOOST_CHECK_EQUAL(b.reserved, 0);

    // A part of a unit paid for takes the whole unit: 30% of one tree is one tree.
    Budget one{MakeBudget(TREES, 10)};
    Contract tiny;
    BOOST_REQUIRE(Accept(one, TreeTerms(), "OEUR", 1, 1000, 5000, tiny) == Result::OK);
    BOOST_REQUIRE(SubmitClaim(tiny, 1, 2000) == Result::OK);
    BOOST_REQUIRE(ConfirmAll(tiny, one, 1, ONE, 2100).paid);
    BOOST_REQUIRE(Expire(tiny, one, 5000) == Result::OK);
    BOOST_CHECK_EQUAL(one.paid_not_restored, 1);

    // The room left for a new contract counts what was paid for.
    Budget full_budget{MakeBudget(TREES, 1000)};
    full_budget.restored = 600;
    full_budget.paid_not_restored = 300;
    BOOST_REQUIRE(CheckBudget(full_budget));
    Contract over;
    BOOST_CHECK(Accept(full_budget, TreeTerms(), "OEUR", 101, 1000, 5000, over) == Result::OVER_BUDGET);
    BOOST_CHECK(Accept(full_budget, TreeTerms(), "OEUR", 100, 1000, 5000, over) == Result::OK);
    // A budget whose three parts pass the cap, or with a negative part, is refused.
    Budget broken{MakeBudget(TREES, 1000)};
    broken.restored = 600;
    broken.paid_not_restored = 401;
    BOOST_CHECK(!CheckBudget(broken));
    broken.paid_not_restored = -1;
    BOOST_CHECK(!CheckBudget(broken));
}

BOOST_AUTO_TEST_SUITE_END()
