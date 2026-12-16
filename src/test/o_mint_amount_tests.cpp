// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// The amount of a stabilization mint.
//
// Rule (decided 12 December 2026): the coins created for an unstable currency
// are the gap between its theoretical rate (the water price) and its measured
// rate, multiplied by the transaction volume of that currency:
//
//   coins = volume x |theoretical - measured| / theoretical
//
// so the mint grows as the currency drifts. Before this rule was written the
// code used |1 - gap|, which shrank the mint as the gap grew and gave nothing
// at a gap of 100%.
//
// What these tests do not cover: the volume itself is still a placeholder (a
// tenth of the block's output value, issue #8), the arithmetic is floating
// point (issue #6), and no mint can be put in a block (issue #16).

#include <consensus/amount.h>
#include <consensus/currency_disappearance_handling.h>
#include <consensus/currency_lifecycle.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_stability.h>
#include <consensus/stabilization_mining.h>
#include <consensus/stabilization_coins.h>
#include <coins.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <uint256.h>
#include <util/transaction_identifier.h>

#include <boost/test/unit_test.hpp>

#include <cstdlib>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

namespace {

/** A block whose transactions pay out `value` units in total. */
CBlock BlockPaying(CAmount value)
{
    CMutableTransaction mtx;
    mtx.vout.emplace_back(value, CScript{} << OP_TRUE);
    CBlock block;
    block.vtx.push_back(MakeTransactionRef(std::move(mtx)));
    return block;
}

/** Coins for OUSD when water costs `theoretical` and O trades at `measured`. */
CAmount Mint(double theoretical, double measured, const CBlock& block)
{
    OConsensus::StabilizationMining mining;
    mining.UpdateStabilityStatus("OUSD", theoretical, measured, measured, /*block_time=*/0, /*height=*/100);
    return mining.CalculateCoinsForCurrency("OUSD", block, /*height=*/101);
}

bool Near(CAmount a, CAmount b) { return std::llabs(a - b) <= 1; } // one unit of floating-point slack (#6)

} // namespace

BOOST_AUTO_TEST_SUITE(o_mint_amount_tests)

BOOST_AUTO_TEST_CASE(mint_is_gap_times_volume)
{
    // The state is kept in memory only here: with a database open the test
    // would write a currency state into it.
    BOOST_REQUIRE(!OConsensus::g_brightid_db);

    const CBlock block{BlockPaying(1'000'000)};
    OConsensus::StabilizationMining probe;
    const CAmount volume{probe.GetTransactionVolumeInCurrency("OUSD", block)};
    BOOST_REQUIRE(volume > 0);

    // Water at 1.50. Measured below the reference:
    BOOST_CHECK(Near(Mint(1.50, 1.20, block), volume * 20 / 100));  // gap 20%
    BOOST_CHECK(Near(Mint(1.50, 0.75, block), volume * 50 / 100));  // gap 50%
    BOOST_CHECK(Near(Mint(1.50, 0.00, block), volume));             // gap 100%
    // Measured above the reference: the gap is counted the same way.
    BOOST_CHECK(Near(Mint(1.50, 1.80, block), volume * 20 / 100));  // gap 20%
    BOOST_CHECK(Near(Mint(1.50, 3.75, block), volume * 150 / 100)); // gap 150%
}

BOOST_AUTO_TEST_CASE(mint_grows_with_the_gap)
{
    BOOST_REQUIRE(!OConsensus::g_brightid_db);
    const CBlock block{BlockPaying(1'000'000)};
    CAmount previous{0};
    for (const double measured : {1.35, 1.20, 1.05, 0.90, 0.60, 0.30, 0.0}) { // drifting further each step
        const CAmount coins{Mint(1.50, measured, block)};
        BOOST_CHECK_MESSAGE(coins > previous, "measured " << measured << ": " << coins << " is not above " << previous);
        previous = coins;
    }
}

BOOST_AUTO_TEST_CASE(mint_is_proportional_to_volume)
{
    BOOST_REQUIRE(!OConsensus::g_brightid_db);
    const CAmount one{Mint(1.50, 0.75, BlockPaying(1'000'000))};
    const CAmount three{Mint(1.50, 0.75, BlockPaying(3'000'000))};
    BOOST_CHECK(one > 0);
    BOOST_CHECK(Near(three, 3 * one));
    BOOST_CHECK_EQUAL(Mint(1.50, 0.75, BlockPaying(0)), 0);
}

BOOST_AUTO_TEST_CASE(no_gap_no_mint)
{
    BOOST_REQUIRE(!OConsensus::g_brightid_db);
    const CBlock block{BlockPaying(1'000'000)};
    BOOST_CHECK_EQUAL(Mint(1.50, 1.50, block), 0);

    OConsensus::StabilizationMining mining; // a currency nobody measured
    BOOST_CHECK_EQUAL(mining.CalculateCoinsForCurrency("OEUR", block, 101), 0);
}

// Decided 12 December 2026: unstable past 5% (for now; meant to become the
// margin of error of the water price average).
BOOST_AUTO_TEST_CASE(unstable_past_five_percent)
{
    BOOST_REQUIRE(!OConsensus::g_brightid_db);
    BOOST_CHECK_EQUAL(OConsensus::StabilizationConfig::STABILITY_THRESHOLD, 0.05);

    const auto unstable = [](double theoretical, double measured) {
        OConsensus::StabilizationMining mining;
        mining.UpdateStabilityStatus("OUSD", theoretical, measured, measured, /*block_time=*/0, /*height=*/100);
        return mining.GetStabilityStatus("OUSD")->IsUnstable();
    };
    BOOST_CHECK(!unstable(1.50, 1.50));
    BOOST_CHECK(!unstable(1.50, 1.44));  // 4% below
    BOOST_CHECK(!unstable(1.50, 1.56));  // 4% above
    BOOST_CHECK(unstable(1.50, 1.41));   // 6% below
    BOOST_CHECK(unstable(1.50, 1.59));   // 6% above
    BOOST_CHECK(unstable(1.50, 1.38));   // 8%: stable under the former 10%
}

// Decided 12 December 2026: pay the formula.
BOOST_AUTO_TEST_CASE(the_whole_mint_is_shared_out)
{
    using OConsensus::SplitMint;
    const auto sum = [](const std::vector<CAmount>& v) { return std::accumulate(v.begin(), v.end(), CAmount{0}); };

    // 10.00 O among three: 3.34, 3.33, 3.33.
    BOOST_CHECK((SplitMint(1000, 3) == std::vector<CAmount>{334, 333, 333}));
    // No maximum per recipient: 50,000.00 O among ten is 5,000.00 O each.
    BOOST_CHECK((SplitMint(5'000'000, 10) == std::vector<CAmount>(10, 500'000)));
    // No minimum per recipient: 0.50 O among ten is 0.05 O each.
    BOOST_CHECK((SplitMint(50, 10) == std::vector<CAmount>(10, 5)));
    // Fewer units than recipients: the first ones receive one unit each.
    BOOST_CHECK((SplitMint(7, 10) == std::vector<CAmount>(7, 1)));
    // Nothing to pay, nobody to pay.
    BOOST_CHECK(SplitMint(0, 10).empty());
    BOOST_CHECK(SplitMint(-5, 10).empty());
    BOOST_CHECK(SplitMint(1000, 0).empty());

    // Whatever the amount and the number of recipients, the shares add up to
    // the amount, none is empty, and they differ by one unit at most.
    for (CAmount total : {CAmount{1}, CAmount{9}, CAmount{10}, CAmount{11}, CAmount{999}, CAmount{123'457}, CAmount{4'000'000'000'000'000'003}}) {
        for (size_t recipients : {size_t{1}, size_t{2}, size_t{10}, size_t{11}, size_t{4999}, size_t{50000}}) {
            const std::vector<CAmount> shares{SplitMint(total, recipients)};
            BOOST_CHECK_EQUAL(sum(shares), total);
            BOOST_CHECK(shares.size() <= recipients);
            BOOST_CHECK(shares.back() >= 1);
            BOOST_CHECK(shares.front() - shares.back() <= 1);
        }
    }

    BOOST_CHECK_EQUAL(OConsensus::MintForGap(1'000'000, 0.20), 200'000);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(1'000'000, 0.0), 0);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(0, 0.20), 0);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(-10, 0.20), 0);
}

// The check of a mint's outputs follows: any positive amount per recipient.
BOOST_AUTO_TEST_CASE(a_mint_output_is_any_positive_amount)
{
    CCoinsView base;
    CCoinsViewCache view{&base};
    const auto accepted = [&view](std::vector<CAmount> amounts) {
        CMutableTransaction mtx;
        for (CAmount amount : amounts) mtx.vout.emplace_back(amount, CScript{} << OP_TRUE);
        return OConsensus::g_stabilization_coins_manager.ValidateStabilizationOutputs(CTransaction{mtx}, view);
    };
    BOOST_CHECK(accepted({5000, 5000}));        // 50.00 O each: inside the former limits
    BOOST_CHECK(accepted({500'000, 500'000}));  // 5,000.00 O each: above the former maximum of 100 O
    BOOST_CHECK(accepted({5, 5, 4}));           // 0.05 O: below the former minimum of 1 O
    BOOST_CHECK(accepted({1}));
    BOOST_CHECK(!accepted({5000, 0}));          // an empty output
    BOOST_CHECK(!accepted({5000, -1}));
    BOOST_CHECK(!accepted({}));
}

// Decided 12 December 2026: when the fiat currency has disappeared, the
// currency is stable when the average measured cost of water is 1 O, and it
// exchanges 1:1 with the other O currencies. Same threshold, same formula.
BOOST_AUTO_TEST_CASE(a_currency_without_fiat_is_judged_on_water_at_one)
{
    const std::string currency{"OZZA"}; // a code no other test uses
    g_currency_lifecycle_manager.ConvertToOOnly(currency, "its fiat currency disappeared", /*height=*/100);
    BOOST_REQUIRE(g_currency_lifecycle_manager.IsOOnlyCurrency(currency));
    auto& handler{g_currency_disappearance_handler};
    const CAmount volume{1'000'000};

    handler.UpdateOOnlyStability(currency, 1.00, 1.0);
    BOOST_CHECK(!handler.IsEmergencyStabilizationNeeded(currency));
    BOOST_CHECK_EQUAL(handler.GetEmergencyStabilizationAmount(currency, volume), 0);

    handler.UpdateOOnlyStability(currency, 1.04, 1.0); // water at 1.04 O: inside 5%
    BOOST_CHECK(!handler.IsEmergencyStabilizationNeeded(currency));
    BOOST_CHECK_EQUAL(handler.GetEmergencyStabilizationAmount(currency, volume), 0);

    handler.UpdateOOnlyStability(currency, 1.08, 1.0); // 8%: stable under the former 10%
    BOOST_CHECK(handler.IsEmergencyStabilizationNeeded(currency));
    BOOST_CHECK(Near(handler.GetEmergencyStabilizationAmount(currency, volume), 80'000));

    // The gap times the volume, on either side of 1 O; no base amount, no cap.
    handler.UpdateOOnlyStability(currency, 1.20, 1.0);
    BOOST_CHECK(Near(handler.GetEmergencyStabilizationAmount(currency, volume), 200'000));
    BOOST_CHECK(Near(handler.GetEmergencyStabilizationAmount(currency, 10 * volume), 2'000'000));
    BOOST_CHECK(Near(handler.GetEmergencyStabilizationAmount(currency, 400'000'000'000), 80'000'000'000)); // past the former cap of 100,000 O
    BOOST_CHECK_EQUAL(handler.GetEmergencyStabilizationAmount(currency, 0), 0);                              // no volume, nothing (former base: 1,000 O)
    handler.UpdateOOnlyStability(currency, 0.80, 1.0);
    BOOST_CHECK(Near(handler.GetEmergencyStabilizationAmount(currency, volume), 200'000));

    // Stable means: water at 1 O within the threshold, and a rate of exactly 1:1.
    BOOST_CHECK(handler.ValidateOOnlyCurrency(currency, 1.04, 1.0));
    BOOST_CHECK(!handler.ValidateOOnlyCurrency(currency, 1.06, 1.0));
    BOOST_CHECK(!handler.ValidateOOnlyCurrency(currency, 1.00, 1.005)); // no margin on the 1:1 rate
    BOOST_CHECK(g_currency_lifecycle_manager.ValidateOOnlyStability(currency, 1.04, 1.0));
    BOOST_CHECK(!g_currency_lifecycle_manager.ValidateOOnlyStability(currency, 1.06, 1.0));
    BOOST_CHECK(!g_currency_lifecycle_manager.ValidateOOnlyStability(currency, 1.00, 1.005));

    g_currency_lifecycle_manager.ClearAllData();
}

// The volume that sizes a mint counts a coin once per block. (Two-model
// review, 13 December 2026: the volume was the sum of every output of every
// transaction, so the same coins sent to oneself through a chain of
// transactions in one block were counted once per hop, and the mint with them.)
namespace {
/** A transaction spending `prevout` and paying the given values. */
CTransactionRef Spend(const COutPoint& prevout, const std::vector<CAmount>& values)
{
    CMutableTransaction mtx;
    mtx.vin.emplace_back(prevout);
    for (const CAmount value : values) mtx.vout.emplace_back(value, CScript{} << OP_TRUE);
    return MakeTransactionRef(std::move(mtx));
}
const COutPoint OUTSIDE{Txid::FromUint256(uint256{7}), 0}; // a coin of an earlier block
} // namespace

BOOST_AUTO_TEST_CASE(a_coin_moved_several_times_in_a_block_counts_once)
{
    OConsensus::StabilizationMining probe;

    // One payment of 1,000,000 units.
    CBlock once;
    once.vtx.push_back(Spend(OUTSIDE, {1'000'000}));
    const CAmount volume{probe.GetTransactionVolumeInCurrency("OUSD", once)};
    BOOST_REQUIRE(volume > 0);

    // The same coins sent on three more times in the same block.
    CBlock chain;
    chain.vtx.push_back(Spend(OUTSIDE, {1'000'000}));
    for (int hop = 0; hop < 3; ++hop) {
        chain.vtx.push_back(Spend(COutPoint{chain.vtx.back()->GetHash(), 0}, {1'000'000}));
    }
    BOOST_CHECK_EQUAL(probe.GetTransactionVolumeInCurrency("OUSD", chain), volume);

    // The order of the transactions in the block does not matter.
    CBlock reversed;
    reversed.vtx.assign(chain.vtx.rbegin(), chain.vtx.rend());
    BOOST_CHECK_EQUAL(probe.GetTransactionVolumeInCurrency("OUSD", reversed), volume);

    // Only the output that is spent in the block is left out: 600,000 and
    // 400,000 are paid, the 600,000 are sent on as 500,000 (100,000 of fees).
    // What remains at the end of the block is 400,000 + 500,000.
    CBlock part;
    part.vtx.push_back(Spend(OUTSIDE, {600'000, 400'000}));
    part.vtx.push_back(Spend(COutPoint{part.vtx[0]->GetHash(), 0}, {500'000}));
    CBlock same;
    same.vtx.push_back(Spend(OUTSIDE, {900'000}));
    BOOST_CHECK_EQUAL(probe.GetTransactionVolumeInCurrency("OUSD", part), probe.GetTransactionVolumeInCurrency("OUSD", same));

    // A transaction that gathers two outputs of the block: both are left out.
    CBlock gathered;
    gathered.vtx.push_back(Spend(OUTSIDE, {300'000}));
    gathered.vtx.push_back(Spend(COutPoint{Txid::FromUint256(uint256{9}), 0}, {700'000}));
    {
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{gathered.vtx[0]->GetHash(), 0});
        mtx.vin.emplace_back(COutPoint{gathered.vtx[1]->GetHash(), 0});
        mtx.vout.emplace_back(1'000'000, CScript{} << OP_TRUE);
        gathered.vtx.push_back(MakeTransactionRef(std::move(mtx)));
    }
    BOOST_CHECK_EQUAL(probe.GetTransactionVolumeInCurrency("OUSD", gathered), volume);

    // Two separate payments are still two payments.
    CBlock two;
    two.vtx.push_back(Spend(OUTSIDE, {1'000'000}));
    two.vtx.push_back(Spend(COutPoint{Txid::FromUint256(uint256{8}), 0}, {1'000'000}));
    BOOST_CHECK_EQUAL(probe.GetTransactionVolumeInCurrency("OUSD", two), 2 * volume);

    // And the mint follows: the chain mints what the single payment mints.
    BOOST_REQUIRE(!OConsensus::g_brightid_db);
    BOOST_CHECK_EQUAL(Mint(1.50, 0.75, chain), Mint(1.50, 0.75, once));
}

// The formula has no ceiling of its own (decided 13 December 2026: no limit).
// It stops at what a 64-bit amount leaves room for in a block, 90 quadrillion
// O, instead of giving an undefined result past the range of the number.
BOOST_AUTO_TEST_CASE(the_formula_stops_only_at_the_number_format)
{
    const CAmount ceiling{9'000'000'000'000'000'000};
    // Far above 21 trillion O (2,100,000,000,000,000 units), and paid.
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(1'000'000'000'000'000'000, 3.0), 3'000'000'000'000'000'000);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(4'500'000'000'000'000'000, 2.0), ceiling);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(1'000'000'000, 1e300), ceiling);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(std::numeric_limits<CAmount>::max(), 2.0), ceiling);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(1'000'000'000, std::numeric_limits<double>::infinity()), ceiling);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(1'000'000'000, std::numeric_limits<double>::quiet_NaN()), 0);
    BOOST_CHECK_EQUAL(OConsensus::MintForGap(1'000'000'000, 0.5), 500'000'000);
}

BOOST_AUTO_TEST_SUITE_END()
