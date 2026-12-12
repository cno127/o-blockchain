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
#include <consensus/o_brightid_db.h>
#include <consensus/stabilization_mining.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/script.h>

#include <boost/test/unit_test.hpp>

#include <cstdlib>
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
    mining.UpdateStabilityStatus("OUSD", theoretical, measured, measured, /*height=*/100);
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

BOOST_AUTO_TEST_SUITE_END()
