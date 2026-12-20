// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// Tests for issue #5, step A: the stability state of each currency is stored,
// changes only when a block joins the active chain, and is put back when the
// block is removed.
//
// The measurements are placed in the measurement database by the test (a
// measurement carried by a transaction needs an identity provider's signature,
// which no test can produce today). The blocks are real regtest blocks.

#include <chain.h>
#include <chainparams.h>
#include <consensus/o_block_undo.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_tx_validation.h>
#include <consensus/stabilization_mining.h>
#include <consensus/validation.h>
#include <hash.h>
#include <measurement/measurement_system.h>
#include <measurement/o_measurement_db.h>
#include <node/miner.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/o_transactions.h>
#include <script/script.h>
#include <streams.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <cmath>

#include <map>
#include <memory>
#include <string>
#include <utility>

namespace {

using OConsensus::g_stabilization_mining;

struct OMonetaryStateSetup : public RegTestingSetup {
    std::unique_ptr<OConsensus::CIdentityUserDB> m_previous_identity_db;
    std::unique_ptr<OMeasurement::CMeasurementDB> m_previous_measurement_db;
    uint8_t m_next_id{1};

    OMonetaryStateSetup()
    {
        m_previous_identity_db = std::move(OConsensus::g_brightid_db);
        m_previous_measurement_db = std::move(OMeasurement::g_measurement_db);
        OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        OMeasurement::g_measurement_db = std::make_unique<OMeasurement::CMeasurementDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        g_stabilization_mining.ClearMemoryForTest();
        for (int i = 0; i < 3; ++i) BOOST_REQUIRE(Submit(NewBlock()));
        BOOST_REQUIRE_EQUAL(Height(), 3);
        BOOST_REQUIRE(State().empty());
    }

    ~OMonetaryStateSetup()
    {
        SetMockTime(0);
        g_stabilization_mining.ClearMemoryForTest();
        OConsensus::g_brightid_db = std::move(m_previous_identity_db);
        OMeasurement::g_measurement_db = std::move(m_previous_measurement_db);
    }

    int Height() { return WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveHeight()); }
    int64_t TipTime() { return WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip()->GetBlockTime()); }

    //! The state held in memory, as bytes.
    std::string State() const
    {
        const std::map<std::string, OConsensus::CurrencyStabilityInfo> all{g_stabilization_mining.GetAllStabilityStatus()};
        if (all.empty()) return "";
        DataStream ss{};
        ss << all;
        return HexStr(ss);
    }

    //! The state held in the database, as bytes.
    std::string Stored() const
    {
        std::string out;
        for (const auto& [currency, bytes] : OConsensus::g_brightid_db->ListCurrencyStatus()) out += currency + "=" + HexStr(bytes) + ";";
        return out;
    }

    //! Ten water prices in USD (stored scale: millionths) and ten OUSD -> USD
    //! rates (plain numbers), all dated `when`.
    void AddMeasurements(int64_t water_price, double rate, int64_t when)
    {
        for (int i = 0; i < 10; ++i) {
            OMeasurement::WaterPriceMeasurement w;
            w.measurement_id = uint256{m_next_id++};
            w.currency_code = "USD";
            w.price = water_price;
            w.price_per_liter = water_price;
            w.timestamp = when;
            w.is_validated = true; // a measurement that counts
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(w.measurement_id, w));
            OMeasurement::ExchangeRateMeasurement e;
            e.measurement_id = uint256{m_next_id++};
            e.from_currency = "OUSD";
            e.to_currency = "USD";
            e.exchange_rate = rate;
            e.timestamp = when;
            e.is_validated = true; // a measurement that counts
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(e.measurement_id, e));
        }
    }

    //! `waters` water prices in USD and `rates` OUSD -> USD rates, all dated `when`.
    int m_new_values{0};
    void AddNew(int waters, int rates, int64_t water_price, double rate, int64_t when)
    {
        const auto id{[this] { return (HashWriter{} << std::string{"a new value"} << m_new_values++).GetSHA256(); }};
        for (int i = 0; i < waters; ++i) {
            OMeasurement::WaterPriceMeasurement w;
            w.measurement_id = id();
            w.currency_code = "USD";
            w.price = water_price;
            w.price_per_liter = water_price;
            w.timestamp = when;
            w.is_validated = true; // a measurement that counts
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(w.measurement_id, w));
        }
        for (int i = 0; i < rates; ++i) {
            OMeasurement::ExchangeRateMeasurement e;
            e.measurement_id = id();
            e.from_currency = "OUSD";
            e.to_currency = "USD";
            e.exchange_rate = rate;
            e.timestamp = when;
            e.is_validated = true; // a measurement that counts
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(e.measurement_id, e));
        }
    }

    //! Ten water prices and ten OUSD -> USD rates as transactions carry them
    //! (both in millionths), turned into records the way block processing does.
    void AddFromTransactions(int64_t price_carried, int64_t rate_carried, int64_t when)
    {
        for (int i = 0; i < 10; ++i) {
            OTransactions::CWaterPriceMeasurementData w;
            w.currency_code = "USD";
            w.price = price_carried;
            w.timestamp = when - i; // distinct records
            w.invite_id = uint256{m_next_id++};
            w.proof_type = "url";
            w.proof_data = "https://example.org/water-1l";
            auto water{OConsensus::WaterPriceRecordFromTx(w, /*height=*/1, /*block_time=*/w.timestamp)};
            water.is_validated = true; // as after its validations
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(water.measurement_id, water));
            OTransactions::CExchangeRateMeasurementData e;
            e.from_currency = "OUSD";
            e.to_currency = "USD";
            e.exchange_rate = rate_carried;
            e.timestamp = when - i;
            e.invite_id = uint256{m_next_id++};
            e.proof_data = "https://example.org/ousd-usd";
            auto rate{OConsensus::ExchangeRateRecordFromTx(e, /*height=*/1, /*block_time=*/e.timestamp)};
            rate.is_validated = true; // as after its validations
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(rate.measurement_id, rate));
        }
    }

    //! A block on the tip. block_time != 0 replaces the time the assembler chose;
    //! coinbase_extra > 0 makes the coinbase pay too much (the block is refused).
    std::shared_ptr<CBlock> NewBlock(int64_t block_time = 0, CAmount coinbase_extra = 0)
    {
        node::BlockAssembler::Options options;
        options.coinbase_output_script = CScript() << OP_TRUE;
        auto block = std::make_shared<CBlock>(
            node::BlockAssembler{m_node.chainman->ActiveChainstate(), m_node.mempool.get(), options}.CreateNewBlock()->block);
        if (block_time != 0) block->nTime = static_cast<uint32_t>(block_time);
        if (coinbase_extra > 0) {
            CMutableTransaction coinbase{*block->vtx[0]};
            coinbase.vout[0].nValue += coinbase_extra;
            block->vtx[0] = MakeTransactionRef(std::move(coinbase));
        }
        node::RegenerateCommitments(*block, *m_node.chainman);
        while (!CheckProofOfWork(block->GetHash(), block->nBits, Params().GetConsensus())) ++block->nNonce;
        return block;
    }

    //! Hand the block to the node. True if the tip moved to it.
    bool Submit(const std::shared_ptr<CBlock>& block)
    {
        bool new_block{false};
        m_node.chainman->ProcessNewBlock(block, /*force_processing=*/true, /*min_pow_checked=*/true, &new_block);
        LOCK(m_node.chainman->GetMutex());
        return m_node.chainman->ActiveChain().Tip()->GetBlockHash() == block->GetHash();
    }

    void InvalidateTip()
    {
        CBlockIndex* tip{WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip())};
        BlockValidationState state;
        BOOST_REQUIRE_MESSAGE(m_node.chainman->ActiveChainstate().InvalidateBlock(state, tip), state.ToString());
    }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_monetary_state_tests, OMonetaryStateSetup)

// What is stored is read back bit for bit, including values that have no
// short decimal form.
BOOST_AUTO_TEST_CASE(stored_value_is_read_back_exactly)
{
    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0 / 3.0, 0.1 + 0.2, 1e-300, /*block_time=*/0, 7);
    const std::string before{State()};
    BOOST_REQUIRE(!before.empty());
    BOOST_CHECK(!Stored().empty());
    g_stabilization_mining.ClearMemoryForTest();
    BOOST_CHECK(State().empty());
    BOOST_CHECK_EQUAL(g_stabilization_mining.LoadFromDisk(), 1);
    BOOST_CHECK_EQUAL(State(), before);
    const auto info{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(info.has_value());
    BOOST_CHECK(info->expected_water_price == 1.0 / 3.0);
    BOOST_CHECK(info->observed_water_price == 0.1 + 0.2);
    BOOST_CHECK(info->observed_exchange_rate == 1e-300);
    BOOST_CHECK_EQUAL(info->last_check_height, 7);
}

// A block that joins the chain recomputes the state; removing the blocks, one
// by one, returns to each earlier state and finally to none.
BOOST_AUTO_TEST_CASE(connect_then_disconnect_returns_to_start)
{
    const uint256 identity_start{OConsensus::g_brightid_db->GetStateHash()};

    // Block 4: water at 1.50 dollars (stored 1,500,000), OUSD at 1.50 = on target.
    AddMeasurements(1'500'000, 1.5, TipTime() - 10);
    BOOST_CHECK(State().empty()); // measurements alone change nothing
    const auto block4{NewBlock()};
    BOOST_REQUIRE(Submit(block4));
    const auto at4{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(at4.has_value());
    BOOST_CHECK(at4->IsStable());
    BOOST_CHECK_EQUAL(at4->last_check_height, 4);
    const std::string state4{State()};
    const std::string stored4{Stored()};
    BOOST_CHECK(!stored4.empty());
    BOOST_CHECK(OConsensus::g_brightid_db->ReadBlockJournal(block4->GetHash()).has_value());

    // Block 5: five more rates at 3.00 move the average to 2.25 = 50% away.
    AddMeasurements(1'500'000, 3.0, TipTime() - 5);
    BOOST_REQUIRE(Submit(NewBlock()));
    const auto at5{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(at5.has_value());
    BOOST_CHECK(at5->IsUnstable());
    BOOST_CHECK_EQUAL(at5->unstable_since_height, 5);
    BOOST_CHECK(State() != state4);
    BOOST_CHECK(Stored() != stored4);

    // Block 6 keeps the currency unstable since block 5.
    BOOST_REQUIRE(Submit(NewBlock()));
    const auto at6{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(at6.has_value());
    BOOST_CHECK_EQUAL(at6->unstable_since_height, 5);
    BOOST_CHECK_EQUAL(at6->last_check_height, 6);

    InvalidateTip(); // 6
    InvalidateTip(); // 5
    BOOST_REQUIRE_EQUAL(Height(), 4);
    BOOST_CHECK_EQUAL(State(), state4);
    BOOST_CHECK_EQUAL(Stored(), stored4);

    InvalidateTip(); // 4
    BOOST_REQUIRE_EQUAL(Height(), 3);
    BOOST_CHECK(State().empty());
    BOOST_CHECK(Stored().empty());
    BOOST_CHECK(OConsensus::g_brightid_db->GetStateHash() == identity_start); // no journal left either
}

// A restart (memory lost, database kept) gives the same state.
BOOST_AUTO_TEST_CASE(restart_keeps_the_state)
{
    AddMeasurements(1'500'000, 2.25, TipTime() - 10);
    BOOST_REQUIRE(Submit(NewBlock()));
    const std::string before{State()};
    BOOST_REQUIRE(!before.empty());
    g_stabilization_mining.ClearMemoryForTest();
    BOOST_REQUIRE(State().empty());
    BOOST_CHECK_EQUAL(g_stabilization_mining.LoadFromDisk(), 1);
    BOOST_CHECK_EQUAL(State(), before);
    // and the block can still be removed after the restart
    InvalidateTip();
    BOOST_CHECK(State().empty());
    BOOST_CHECK(Stored().empty());
}

// A block that is only tested, and a block that is refused, change nothing.
BOOST_AUTO_TEST_CASE(tested_or_refused_block_changes_nothing)
{
    AddMeasurements(1'500'000, 2.25, TipTime() - 10);
    const uint256 identity_before{OConsensus::g_brightid_db->GetStateHash()};
    {
        const auto block{NewBlock()};
        LOCK(cs_main);
        BlockValidationState state;
        BOOST_REQUIRE_MESSAGE(TestBlockValidity(state, Params(), m_node.chainman->ActiveChainstate(), *block,
                                                m_node.chainman->ActiveChain().Tip(), /*fCheckPOW=*/true, /*fCheckMerkleRoot=*/true),
                              state.ToString());
    }
    BOOST_CHECK(State().empty());
    BOOST_REQUIRE(!Submit(NewBlock(/*block_time=*/0, /*coinbase_extra=*/1000 * COIN)));
    BOOST_CHECK_EQUAL(Height(), 3);
    BOOST_CHECK(State().empty());
    BOOST_CHECK(Stored().empty());
    BOOST_CHECK(OConsensus::g_brightid_db->GetStateHash() == identity_before);
}

// The 7 days are counted back from the block's time, not from the node's
// clock: a node whose clock is a month ahead computes the same state from the
// same block, and measurements dated after the block's time are not counted.
BOOST_AUTO_TEST_CASE(window_ends_at_block_time_not_at_the_clock)
{
    const int64_t tip_time{TipTime()};
    AddMeasurements(1'500'000, 2.25, tip_time - 10);
    SetMockTime(tip_time + 30 * 24 * 60 * 60);
    // The clock-based average, as the commands compute it, finds nothing now.
    BOOST_CHECK(!OMeasurement::g_measurement_system.GetAverageWaterPriceWithConfidence("USD", 7).has_value());
    BOOST_REQUIRE(Submit(NewBlock(/*block_time=*/tip_time + 60)));
    const auto info{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(info.has_value());
    BOOST_CHECK(info->IsUnstable());
    const std::string state_a{State()};

    // Rates dated one hour after the next block's time do not move its state...
    AddMeasurements(1'500'000, 1.5, tip_time + 120 + 3600);
    BOOST_REQUIRE(Submit(NewBlock(/*block_time=*/tip_time + 120)));
    const auto next{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(next.has_value());
    BOOST_CHECK(next->observed_exchange_rate == info->observed_exchange_rate);
    // ...and count once a block's time has passed them.
    BOOST_REQUIRE(Submit(NewBlock(/*block_time=*/tip_time + 120 + 3601)));
    const auto later{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(later.has_value());
    BOOST_CHECK(later->observed_exchange_rate != info->observed_exchange_rate);

    InvalidateTip();
    InvalidateTip();
    BOOST_CHECK_EQUAL(State(), state_a);
}

// One scale. A water price and an exchange rate carried by transactions with
// real figures: water at 1.50 dollars and 1 OUSD trading at 1.50 dollars is a
// stable currency; trading at 1.20 it is 20% away, not 100%.
BOOST_AUTO_TEST_CASE(a_price_and_a_rate_from_transactions_are_compared_on_one_scale)
{
    AddFromTransactions(/*price 1.50*/ 1'500'000, /*rate 1.50*/ 1'500'000, TipTime() - 10);
    BOOST_REQUIRE(Submit(NewBlock()));
    const auto on_target{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(on_target.has_value());
    BOOST_CHECK(on_target->IsStable());
    BOOST_CHECK(std::abs(on_target->expected_water_price - 1.5) < 1e-9);
    BOOST_CHECK(std::abs(on_target->observed_exchange_rate - 1.5) < 1e-9);
    BOOST_CHECK(on_target->stability_ratio < 1e-9);
}

BOOST_AUTO_TEST_CASE(the_gap_is_the_real_gap)
{
    AddFromTransactions(/*price 1.50*/ 1'500'000, /*rate 1.20*/ 1'200'000, TipTime() - 10);
    BOOST_REQUIRE(Submit(NewBlock()));
    const auto off{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(off.has_value());
    BOOST_CHECK(off->IsUnstable());
    BOOST_CHECK_MESSAGE(std::abs(off->stability_ratio - 0.20) < 1e-9, "gap is " + std::to_string(off->stability_ratio) + ", expected 0.20");
}

// The same price gives the same record whichever way it arrives, and every
// average is in fiat units.
BOOST_AUTO_TEST_CASE(one_scale_for_every_way_in_and_every_average)
{
    using namespace OMeasurement;
    BOOST_CHECK_EQUAL(WATER_PRICE_UNITS, 1'000'000);
    // Entered by a command as 1.50: the record a transaction carrying 1,500,000 gives.
    OTransactions::CWaterPriceMeasurementData carried;
    carried.currency_code = "USD";
    carried.price = 1'500'000;
    BOOST_CHECK_EQUAL(OConsensus::WaterPriceRecordFromTx(carried, 1, carried.timestamp).price, WaterPriceFromFiat(1.50));
    BOOST_CHECK_EQUAL(OConsensus::WaterPriceRecordFromTx(carried, 1, carried.timestamp).price_per_liter, WaterPriceFromFiat(1.50));
    // Rounded, not cut (1.15 * 100 was stored as 114).
    BOOST_CHECK_EQUAL(WaterPriceFromFiat(1.15), 1'150'000);
    BOOST_CHECK_EQUAL(WaterPriceFromFiat(0.29), 290'000);
    BOOST_CHECK_EQUAL(WaterPriceFromFiat(2.05), 2'050'000);
    BOOST_CHECK(std::abs(WaterPriceToFiat(1'150'000) - 1.15) < 1e-12);
    // A rate carried as 1,200,000 is kept as 1.2.
    OTransactions::CExchangeRateMeasurementData rate;
    rate.exchange_rate = 1'200'000;
    BOOST_CHECK(std::abs(OConsensus::ExchangeRateRecordFromTx(rate, 1, rate.timestamp).exchange_rate - 1.2) < 1e-12);

    const int64_t now{TipTime()};
    SetMockTime(now);
    AddFromTransactions(1'500'000, 1'500'000, now - 10);
    const auto with_confidence{g_measurement_system.GetAverageWaterPriceWithConfidenceAt("USD", 7, now)};
    BOOST_REQUIRE(with_confidence.has_value());
    BOOST_CHECK(std::abs(with_confidence->value - 1.5) < 1e-9);
    const auto plain{g_measurement_system.GetAverageWaterPrice("USD", 7)};
    BOOST_REQUIRE(plain.has_value());
    BOOST_CHECK(std::abs(*plain - 1.5) < 1e-9);
    // The plausibility range of a new price is around 1.50, in the unit of the
    // value it is given: 1.50 is inside, 150 (the same price in cents) is not.
    double deviation{0};
    BOOST_CHECK(g_measurement_system.ValidateGaussianRange(MeasurementType::WATER_PRICE, "USD", 1.5, deviation));
    const auto range{g_measurement_system.GetGaussianRange(MeasurementType::WATER_PRICE, "USD")};
    BOOST_CHECK(range.first <= 1.5 && 1.5 <= range.second);
    BOOST_CHECK(range.second < 150.0);
    // A new record at the same price passes the automatic range check.
    OTransactions::CWaterPriceMeasurementData next;
    next.currency_code = "USD";
    next.price = 1'500'000;
    next.proof_type = "url";
    next.proof_data = "https://example.org/water-1l";
    next.timestamp = now;
    const auto checked{g_measurement_system.PerformAutomatedValidation(OConsensus::WaterPriceRecordFromTx(next, 1, next.timestamp))};
    BOOST_CHECK(checked.result != AutomatedValidationResult::FAILED_GAUSSIAN);
    SetMockTime(0);
}

// The statistics a node reports are counts of what it has stored, so that two
// nodes holding the same chain give the same answer, also after a restart.
// (They were counters kept in memory that block processing never raised: a
// node answered 0 water prices while holding and averaging them.)
BOOST_AUTO_TEST_CASE(statistics_count_what_is_stored)
{
    using OMeasurement::g_measurement_system;
    auto stats{g_measurement_system.GetMeasurementStatistics()};
    BOOST_CHECK_EQUAL(stats["total_water_prices"], 0);
    BOOST_CHECK_EQUAL(stats["total_exchange_rates"], 0);
    BOOST_CHECK_EQUAL(stats["total_invites"], 0);
    BOOST_CHECK_EQUAL(stats["measurements_received"], 0);

    AddFromTransactions(1'500'000, 1'500'000, TipTime() - 10); // ten water prices, ten rates
    OMeasurement::MeasurementInvite invite;
    invite.invite_id = uint256{m_next_id++};
    invite.expires_at = TipTime() + 3600;
    BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(invite.invite_id, invite));

    stats = g_measurement_system.GetMeasurementStatistics();
    BOOST_CHECK_EQUAL(stats["total_water_prices"], 10);
    BOOST_CHECK_EQUAL(stats["total_exchange_rates"], 10);
    BOOST_CHECK_EQUAL(stats["total_invites"], 1);
    BOOST_CHECK_EQUAL(stats["measurements_received"], 20);
    BOOST_CHECK_EQUAL(g_measurement_system.GetTotalMeasurementCount(), 20U);
}

// 1 O is the price of ONE LITER of water. Water is sold in containers that are
// not exactly a liter (0.95 L, a US quart, 33.8 US fluid ounces), so a record
// keeps the price paid and the price per liter. Every average is per liter.
// Before: the averages read the price of the container.
BOOST_AUTO_TEST_CASE(the_average_is_per_liter_whatever_the_container)
{
    using namespace OMeasurement;
    const int64_t now{TipTime()};
    SetMockTime(now);
    // Five bottles, all at 1.50 a liter, none of them a liter.
    const struct { double volume; const char* unit; int64_t paid; } bottles[]{
        {0.95, "L", 1'425'000},        // 1.425 for 0.95 L
        {1.1, "L", 1'650'000},         // 1.65 for 1.1 L
        {900.0, "mL", 1'350'000},      // 1.35 for 900 mL
        {1.0, "US quart", 1'419'529},  // 0.946352946 L
        {33.8, "US fl oz", 1'499'378}, // 0.999585299 L
    };
    for (const auto& bottle : bottles) {
        WaterPriceMeasurement w;
        w.measurement_id = uint256{m_next_id++};
        w.currency_code = "USD";
        w.price = bottle.paid;
        w.volume = bottle.volume;
        w.volume_unit = bottle.unit;
        w.price_per_liter = 1'500'000;
        w.timestamp = now - 10;
        w.is_validated = true;
        BOOST_REQUIRE(g_measurement_db->WriteWaterPrice(w.measurement_id, w));
    }
    const auto with_confidence{g_measurement_system.GetAverageWaterPriceWithConfidenceAt("USD", 7, now)};
    BOOST_REQUIRE(with_confidence.has_value());
    BOOST_CHECK_MESSAGE(std::abs(with_confidence->value - 1.5) < 1e-9, "the average is " + std::to_string(with_confidence->value) + ", not 1.5 a liter");
    const auto plain{g_measurement_system.GetAverageWaterPrice("USD", 7)};
    BOOST_REQUIRE(plain.has_value());
    BOOST_CHECK_MESSAGE(std::abs(*plain - 1.5) < 1e-9, "the average is " + std::to_string(*plain) + ", not 1.5 a liter");
    // The same price per liter five times: no spread at all.
    BOOST_CHECK_MESSAGE(std::abs(g_measurement_system.CalculateVolatility(MeasurementType::WATER_PRICE, "USD", 7)) < 1e-9,
                        "five bottles at one price per liter are given as a spread of prices");
    // A new price is judged against that average per liter too, not by what was paid for its container.
    WaterPriceMeasurement right_per_liter;
    right_per_liter.currency_code = "USD";
    right_per_liter.price = 1'200'000;           // a small container
    right_per_liter.price_per_liter = 1'500'000; // at the going price per liter
    right_per_liter.timestamp = now;
    BOOST_CHECK(g_measurement_system.PerformAutomatedValidation(right_per_liter).result != AutomatedValidationResult::FAILED_GAUSSIAN);
    WaterPriceMeasurement wrong_per_liter{right_per_liter};
    wrong_per_liter.price = 1'500'000;           // the going price, but
    wrong_per_liter.price_per_liter = 1'200'000; // for more than a liter: 20% under
    BOOST_CHECK(g_measurement_system.PerformAutomatedValidation(wrong_per_liter).result == AutomatedValidationResult::FAILED_GAUSSIAN);
    SetMockTime(0);
}

// Two currencies get a status in the same block: the journal of the block is
// stored once for both, not once per currency. (No user is verified here, so
// the block carries no invitation: the journal is stored empty when it opens,
// then once with the two statuses.)
BOOST_AUTO_TEST_CASE(the_statuses_a_block_changes_are_noted_in_its_journal_together)
{
    AddMeasurements(1'500'000, 1.5, TipTime() - 10); // dollars
    for (int i = 0; i < 10; ++i) {                   // euros
        OMeasurement::WaterPriceMeasurement w;
        w.measurement_id = uint256{m_next_id++};
        w.currency_code = "EUR";
        w.price = 1'200'000;
        w.price_per_liter = 1'200'000;
        w.timestamp = TipTime() - 10;
        w.is_validated = true; // a measurement that counts
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(w.measurement_id, w));
        OMeasurement::ExchangeRateMeasurement e;
        e.measurement_id = uint256{m_next_id++};
        e.from_currency = "OEUR";
        e.to_currency = "EUR";
        e.exchange_rate = 1.2;
        e.timestamp = TipTime() - 10;
        e.is_validated = true; // a measurement that counts
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(e.measurement_id, e));
    }
    BOOST_REQUIRE(!g_stabilization_mining.GetStabilityStatus("OUSD").has_value());
    BOOST_REQUIRE(!g_stabilization_mining.GetStabilityStatus("OEUR").has_value());

    const int stores{OConsensus::OJournalStoresForTesting()};
    const auto block{NewBlock()};
    BOOST_REQUIRE(Submit(block));
    const int stored{OConsensus::OJournalStoresForTesting() - stores};
    BOOST_REQUIRE(g_stabilization_mining.GetStabilityStatus("OUSD").has_value());
    BOOST_REQUIRE(g_stabilization_mining.GetStabilityStatus("OEUR").has_value());
    BOOST_CHECK_MESSAGE(stored == 2, "the journal of a block that changes two statuses was stored " << stored << " times, not 2");
}

// ---------------------------------------------------------------------------
// A currency is minted once it has been unstable for 24 hours, counted by the
// time of the blocks (decided on 15 and 16 December 2026). The wait was 144
// blocks, whatever time they took.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(the_wait_before_a_mint_is_24_hours_of_block_time)
{
    const int64_t DAY{24 * 60 * 60};
    const auto due{[&] { return OConsensus::ShouldTriggerStabilization(*NewBlock(), Height() + 1); }};
    const auto mine_at{[&](int64_t when) { SetMockTime(when); BOOST_REQUIRE(Submit(NewBlock(when))); }};
    const int64_t start{TipTime() + 60};

    // Block 4 finds OUSD unstable: water at 1.50 dollars, the rate at 3.00.
    AddMeasurements(1'500'000, 3.0, start - 10);
    mine_at(start);
    const auto found{g_stabilization_mining.GetStabilityStatus("OUSD")};
    BOOST_REQUIRE(found.has_value());
    BOOST_REQUIRE(found->IsUnstable());
    BOOST_CHECK(!due());

    // One second short of 24 hours: not yet. (New values have come meanwhile:
    // without them the average could not be calculated.)
    AddMeasurements(1'500'000, 3.0, start + 100);
    mine_at(start + DAY - 1);
    BOOST_CHECK(!due());
    // 24 hours, three blocks after the first: the next block mints.
    mine_at(start + DAY);
    BOOST_CHECK_EQUAL(Height(), 6);
    BOOST_CHECK_MESSAGE(due(), "unstable for 24 hours of block time, and no mint is due");
}

BOOST_AUTO_TEST_CASE(many_blocks_in_little_time_do_not_bring_a_mint)
{
    const int64_t DAY{24 * 60 * 60};
    const auto due{[&] { return OConsensus::ShouldTriggerStabilization(*NewBlock(), Height() + 1); }};
    const auto mine_at{[&](int64_t when) { SetMockTime(when); BOOST_REQUIRE(Submit(NewBlock(when))); }};
    const int64_t start{TipTime() + 60};

    AddMeasurements(1'500'000, 3.0, start - 10);
    mine_at(start);
    BOOST_REQUIRE(g_stabilization_mining.GetStabilityStatus("OUSD")->IsUnstable());
    // 150 blocks in 150 seconds.
    for (int i = 1; i <= 150; ++i) mine_at(start + i);
    BOOST_CHECK_EQUAL(Height(), 154);
    BOOST_CHECK_MESSAGE(!due(), "150 blocks in 150 seconds, and a mint is due");
    // The same chain, 24 hours after the first block: due.
    AddMeasurements(1'500'000, 3.0, start + 200);
    mine_at(start + DAY);
    BOOST_CHECK_MESSAGE(due(), "unstable for 24 hours of block time, and no mint is due");
}

// The record of a currency keeps the time of the block that found it unstable
// and the time of the last block that checked it; the mint is due when the
// second is 24 hours after the first.
BOOST_AUTO_TEST_CASE(the_record_keeps_the_two_times_of_the_wait)
{
    const int64_t DAY{OConsensus::StabilizationConfig::UNSTABLE_SECONDS};
    BOOST_CHECK_EQUAL(DAY, 86'400);
    const auto info{[] { return *g_stabilization_mining.GetStabilityStatus("OUSD"); }};

    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.5, 1.0, /*block_time=*/1'000, 10);
    BOOST_CHECK_EQUAL(info().unstable_since_time, 1'000);
    BOOST_CHECK_EQUAL(info().last_check_time, 1'000);
    BOOST_CHECK(!OConsensus::IsMintDue(info()));
    // Nothing is created during the wait.
    const auto block{NewBlock()};
    BOOST_CHECK_EQUAL(g_stabilization_mining.CalculateStabilizationCoins(*block, 11), 0);
    BOOST_CHECK(g_stabilization_mining.CreateStabilizationTransactions(*block, 11).empty());
    // Still unstable later: the first time stays, the second moves.
    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.4, 1.0, /*block_time=*/1'000 + DAY - 1, 11);
    BOOST_CHECK_EQUAL(info().unstable_since_time, 1'000);
    BOOST_CHECK_EQUAL(info().last_check_time, 1'000 + DAY - 1);
    BOOST_CHECK(!OConsensus::IsMintDue(info()));
    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.4, 1.0, /*block_time=*/1'000 + DAY, 12);
    BOOST_CHECK(OConsensus::IsMintDue(info()));
    BOOST_CHECK(g_stabilization_mining.CalculateStabilizationCoins(*block, 13) > 0); // and once the wait is over, something is
    // Written and read back, the record holds both times.
    {
        DataStream ss{};
        ss << info();
        OConsensus::CurrencyStabilityInfo read;
        ss >> read;
        BOOST_CHECK_EQUAL(read.unstable_since_time, 1'000);
        BOOST_CHECK_EQUAL(read.last_check_time, 1'000 + DAY);
        BOOST_CHECK(OConsensus::IsMintDue(read));
    }
    // Stable: no time of instability, and nothing due however long ago it was.
    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.0, 1.0, /*block_time=*/1'000 + 5 * DAY, 13);
    BOOST_CHECK_EQUAL(info().unstable_since_time, 0);
    BOOST_CHECK_EQUAL(info().last_check_time, 1'000 + 5 * DAY);
    BOOST_CHECK(!OConsensus::IsMintDue(info()));
    // A block dated before the one that found it unstable (block times may step back): not due.
    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.5, 1.0, /*block_time=*/9'000, 14);
    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.5, 1.0, /*block_time=*/8'000, 15);
    BOOST_CHECK(!OConsensus::IsMintDue(info()));
}

// ---------------------------------------------------------------------------
// An average is calculated again only with enough NEW values: at least 10
// water prices and 10 exchange rates dated in the 24 hours that end at the
// block (decided on 16 December 2026). An average over very few values, or
// over no new one, means nothing. Before: 5 values anywhere in the last 7
// days were enough, at every block.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(a_currency_is_judged_from_ten_new_values_of_each_kind)
{
    const int64_t DAY{24 * 60 * 60};
    const auto mine_at{[&](int64_t when) { SetMockTime(when); BOOST_REQUIRE(Submit(NewBlock(when))); }};
    const auto status{[] { return g_stabilization_mining.GetStabilityStatus("OUSD"); }};
    const auto judged{[&] { return status().has_value() && (status()->IsStable() || status()->IsUnstable()); }};
    const int64_t t{TipTime() + 60};

    // Nine water prices and nine rates (water at 1.50 dollars, the rate at 3.00): not enough.
    AddNew(9, 9, 1'500'000, 3.0, t - 10);
    mine_at(t);
    BOOST_CHECK_MESSAGE(!judged(), "the currency is judged on nine new values of each kind");
    // A tenth water price: the rates are still nine.
    AddNew(1, 0, 1'500'000, 3.0, t + 10);
    mine_at(t + 20);
    BOOST_CHECK_MESSAGE(!judged(), "the currency is judged on nine new exchange rates");
    // The tenth rate.
    AddNew(0, 1, 1'500'000, 3.0, t + 30);
    mine_at(t + 40);
    BOOST_REQUIRE(judged());
    BOOST_CHECK(status()->IsUnstable());

    // New means dated in the 24 hours that end at the block. One second after
    // the last value has left them, with 20 values in the 7 days of the
    // average: not judged any more.
    mine_at(t + 30 + DAY + 1);
    BOOST_CHECK_MESSAGE(!judged(), "the currency is judged with no value dated in the last 24 hours");

    // Both ends count: ten of each dated exactly 24 hours before the block are new.
    const int64_t x{t + 2 * DAY};
    AddNew(10, 10, 1'500'000, 3.0, x);
    mine_at(x + DAY);
    BOOST_REQUIRE(judged());
    BOOST_CHECK(status()->IsUnstable());
    // Dated 24 hours and one second before the block, they are not.
    const int64_t y{x + DAY + 100};
    AddNew(10, 10, 1'500'000, 3.0, y);
    mine_at(y + DAY + 1);
    BOOST_CHECK_MESSAGE(!judged(), "values dated 24 hours and one second before the block count as new");
}

// While the average of an unstable currency cannot be calculated, nothing is
// created for it: no reward and no fine on its last known gap. When it can be
// calculated again and the currency is still unstable, the 24-hour wait starts
// again from that block.
BOOST_AUTO_TEST_CASE(the_fine_stops_while_the_average_cannot_be_calculated)
{
    const int64_t DAY{24 * 60 * 60};
    const auto due{[&] { return OConsensus::ShouldTriggerStabilization(*NewBlock(), Height() + 1); }};
    const auto mine_at{[&](int64_t when) { SetMockTime(when); BOOST_REQUIRE(Submit(NewBlock(when))); }};
    const auto status{[] { return *g_stabilization_mining.GetStabilityStatus("OUSD"); }};
    const int64_t start{TipTime() + 60};

    AddNew(10, 10, 1'500'000, 3.0, start - 10);
    mine_at(start);
    BOOST_REQUIRE(status().IsUnstable());
    BOOST_CHECK(!due());
    // New values keep coming: after 24 hours the fine is due.
    AddNew(10, 10, 1'500'000, 3.0, start + DAY / 2);
    mine_at(start + DAY / 2 + 10);
    BOOST_CHECK(!due());
    mine_at(start + DAY);
    BOOST_REQUIRE(status().IsUnstable());
    BOOST_REQUIRE(due());
    const double gap{status().stability_ratio};

    // A day later no new value has come.
    mine_at(start + 2 * DAY);
    BOOST_CHECK_MESSAGE(!due(), "a currency whose average cannot be calculated is still fined, on its last known gap");
    BOOST_CHECK(!status().IsUnstable());
    BOOST_CHECK(!status().IsStable());
    BOOST_CHECK(status().stability_ratio == gap); // the record keeps the last calculated values
    mine_at(start + 2 * DAY + 50);
    BOOST_CHECK(!due());

    // The values come back, still 100% away: unstable, and the wait starts at this block.
    const int64_t back{start + 2 * DAY + 200};
    AddNew(10, 10, 1'500'000, 3.0, back - 100);
    mine_at(back);
    BOOST_REQUIRE(status().IsUnstable());
    BOOST_CHECK_MESSAGE(status().unstable_since_time == back, "the wait runs from " << status().unstable_since_time << ", not from the block where the average came back, " << back);
    BOOST_CHECK(!due());
    AddNew(10, 10, 1'500'000, 3.0, back + DAY / 2);
    mine_at(back + DAY - 1);
    BOOST_CHECK(!due());
    mine_at(back + DAY);
    BOOST_CHECK(due());
}

// A currency that was stable and is no longer measured is not counted as
// stable: its users receive no reward. The mark leaves with its block.
BOOST_AUTO_TEST_CASE(a_currency_no_longer_measured_is_not_counted_as_stable)
{
    const int64_t DAY{24 * 60 * 60};
    const auto mine_at{[&](int64_t when) { SetMockTime(when); BOOST_REQUIRE(Submit(NewBlock(when))); }};
    const auto counted_stable{[] {
        const auto stable{g_stabilization_mining.GetStableCurrencies()};
        return std::find(stable.begin(), stable.end(), "OUSD") != stable.end();
    }};
    const int64_t start{TipTime() + 60};

    AddNew(10, 10, 1'500'000, 1.5, start - 10); // on target
    mine_at(start);
    BOOST_REQUIRE(counted_stable());
    const std::string judged{State()};

    mine_at(start + DAY + 1);
    BOOST_CHECK_MESSAGE(!counted_stable(), "a currency with no new value is still counted as stable");
    const std::string not_calculated{State()};
    BOOST_CHECK(not_calculated != judged);
    InvalidateTip();
    BOOST_CHECK_EQUAL(State(), judged);
    mine_at(start + DAY + 2);
    BOOST_CHECK(!counted_stable());
    BOOST_CHECK_EQUAL(State(), not_calculated); // marked once: later blocks write nothing more
    mine_at(start + DAY + 3);
    BOOST_CHECK_EQUAL(State(), not_calculated);

    // New values on target: stable again.
    AddNew(10, 10, 1'500'000, 1.5, start + DAY + 100);
    mine_at(start + DAY + 200);
    BOOST_CHECK(counted_stable());
}

// Each kind must have its own new values: ten new water prices do not make up
// for exchange rates that stopped coming, nor the other way round. And a value
// dated after the block is not a new value of that block (block times may
// step back a little).
BOOST_AUTO_TEST_CASE(each_kind_of_measurement_must_have_its_new_values)
{
    const int64_t DAY{24 * 60 * 60};
    const auto mine_at{[&](int64_t when) { SetMockTime(when); BOOST_REQUIRE(Submit(NewBlock(when))); }};
    const auto status{[] { return g_stabilization_mining.GetStabilityStatus("OUSD"); }};
    const auto judged{[&] { return status().has_value() && (status()->IsStable() || status()->IsUnstable()); }};
    const int64_t t{TipTime() + 60};

    // Ten new exchange rates and nine new water prices: not judged.
    AddNew(9, 10, 1'500'000, 3.0, t - 10);
    mine_at(t);
    BOOST_CHECK_MESSAGE(!judged(), "the currency is judged on nine new water prices");
    AddNew(1, 0, 1'500'000, 3.0, t + 10);
    mine_at(t + 20);
    BOOST_REQUIRE(judged());

    // A day later the water prices keep coming and the exchange rates do not.
    const int64_t u{t + DAY + 100};
    AddNew(10, 0, 1'500'000, 3.0, u - 10);
    mine_at(u);
    BOOST_CHECK_MESSAGE(!judged(), "the currency is still judged when no new exchange rate has come");

    // The other way round: the exchange rates come, the water prices are a day old.
    const int64_t v{u + DAY + 100};
    AddNew(0, 10, 1'500'000, 3.0, v - 10);
    mine_at(v);
    BOOST_CHECK_MESSAGE(!judged(), "the currency is judged when no new water price has come");

    // Ten water prices dated after the block, with ten new exchange rates: not judged.
    const int64_t w{v + DAY + 100};
    AddNew(0, 10, 1'500'000, 3.0, w - 10);
    AddNew(10, 0, 1'500'000, 3.0, w + 50);
    mine_at(w);
    BOOST_CHECK_MESSAGE(!judged(), "the currency is judged on water prices dated after the block");

    // Ten exchange rates dated after the block, with ten new water prices: not judged.
    const int64_t y{w + DAY + 500};
    AddNew(10, 0, 1'500'000, 3.0, y - 10);
    AddNew(0, 10, 1'500'000, 3.0, y + 50);
    mine_at(y);
    BOOST_CHECK_MESSAGE(!judged(), "the currency is judged on exchange rates dated after the block");

    // A block dated after them: ten new values of each kind, judged again.
    mine_at(y + 100);
    BOOST_REQUIRE(judged());
    BOOST_CHECK(status()->IsUnstable());
}

// The mark is stored (a node that restarts reads it), and it is written once:
// the blocks that follow note nothing for the currency in their journal.
BOOST_AUTO_TEST_CASE(the_mark_is_stored_and_written_once)
{
    const int64_t DAY{24 * 60 * 60};
    const auto mine_at{[&](int64_t when) { SetMockTime(when); BOOST_REQUIRE(Submit(NewBlock(when))); }};
    const auto tip{[&] { return WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip()->GetBlockHash()); }};
    const auto journal_size{[](const uint256& block) {
        const auto journal{OConsensus::g_brightid_db->ReadBlockJournal(block)};
        BOOST_REQUIRE(journal.has_value());
        return journal->size();
    }};
    const uint256 quiet_block{tip()}; // a block of the chain of the test: it changed nothing
    const int64_t start{TipTime() + 60};

    AddNew(10, 10, 1'500'000, 1.5, start - 10);
    mine_at(start);
    BOOST_REQUIRE(g_stabilization_mining.GetStabilityStatus("OUSD")->IsStable());
    const std::string stored_judged{Stored()};
    BOOST_CHECK(journal_size(tip()) > journal_size(quiet_block)); // the block that judged noted the currency

    mine_at(start + DAY + 1); // no new value: marked
    const std::string marked{State()};
    BOOST_CHECK(!g_stabilization_mining.GetStabilityStatus("OUSD")->IsStable());
    BOOST_CHECK_MESSAGE(Stored() != stored_judged, "the mark is in memory and not in the database");
    BOOST_CHECK(journal_size(tip()) > journal_size(quiet_block)); // the block that marked noted it

    mine_at(start + DAY + 2);
    BOOST_CHECK_MESSAGE(journal_size(tip()) == journal_size(quiet_block),
                        "a block notes a currency that is already marked: its journal has " << journal_size(tip()) << " bytes, an empty one " << journal_size(quiet_block));
    BOOST_CHECK_EQUAL(State(), marked);

    // A node that restarts reads the mark.
    g_stabilization_mining.ClearMemoryForTest();
    BOOST_REQUIRE(State().empty());
    BOOST_CHECK_EQUAL(g_stabilization_mining.LoadFromDisk(), 1);
    BOOST_CHECK_EQUAL(State(), marked);
}

BOOST_AUTO_TEST_SUITE_END()
