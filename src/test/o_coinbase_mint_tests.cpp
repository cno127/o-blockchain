// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Issue #16: the coins the protocol creates travel in the block.
//
// Decided 12 December 2026: a stabilization mint is carried as extra outputs
// of the block's reward transaction. Before, the miner added transactions
// without inputs that the base rules refuse (from the first block where a mint
// was due the node could not build a block at all), and the node added the
// coins to its own records although the block did not carry them.
//
// The cases look at what the miner produces and at what the chain accepts,
// refuses, and takes back.

#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <consensus/brightid_integration.h>
#include <consensus/consensus.h>
#include <consensus/o_block_undo.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_coinbase_mint.h>
#include <consensus/stabilization_consensus.h>
#include <consensus/stabilization_mining.h>
#include <consensus/tx_check.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <hash.h>
#include <key.h>
#include <measurement/o_measurement_db.h>
#include <node/miner.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using OConsensus::g_stabilization_mining;
using OConsensus::CoinbaseMint;
using OConsensus::MintMarkerKind;
using OConsensus::MintMarkerScript;
using OConsensus::ReadCoinbaseMint;

const CScript PAY_A{CScript() << OP_1};
const CScript PAY_B{CScript() << OP_2};
const CScript MINER{CScript() << OP_TRUE};

struct OCoinbaseMintSetup : public RegTestingSetup {
    std::unique_ptr<OConsensus::CIdentityUserDB> m_previous_identity_db;
    std::unique_ptr<OMeasurement::CMeasurementDB> m_previous_measurement_db;
    int m_users{0};
    CBlockIndex* m_removed{nullptr};

    OCoinbaseMintSetup()
    {
        m_previous_identity_db = std::move(OConsensus::g_brightid_db);
        m_previous_measurement_db = std::move(OMeasurement::g_measurement_db);
        OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        OMeasurement::g_measurement_db = std::make_unique<OMeasurement::CMeasurementDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        g_stabilization_mining.ClearMemoryForTest();
        for (int i = 0; i < 3; ++i) BOOST_REQUIRE(Submit(NewBlock()));
        BOOST_REQUIRE_EQUAL(Height(), 3);
    }

    ~OCoinbaseMintSetup()
    {
        g_stabilization_mining.ClearMemoryForTest();
        OConsensus::g_brightid_db = std::move(m_previous_identity_db);
        OMeasurement::g_measurement_db = std::move(m_previous_measurement_db);
    }

    //! Verified users born in a currency that stays stable: they receive the mints.
    void AddUsers(int count)
    {
        for (int i = 0; i < count; ++i) {
            const std::string address{"coinbase_mint_test_user_" + std::to_string(m_users++)};
            VerifiedUser user;
            user.brightid_address = address;
            user.context_id = "USA:OUSD";
            user.status = BrightIDStatus::VERIFIED;
            user.verification_timestamp = 1700000000;
            user.expiration_timestamp = 4000000000;
            user.is_active = true;
            BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(address, user));
            BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(address, HexStr(GenerateRandomKey().GetPubKey())));
        }
    }

    //! OUSD stable; the given currency 50% away from its reference for longer than the waiting period.
    static void MakeDue(const std::string& currency)
    {
        g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.0, 1.0, /*block_time=*/0, 0);
        g_stabilization_mining.UpdateStabilityStatus(currency, 1.0, 1.5, 1.0, /*block_time=*/1, 0);
        g_stabilization_mining.UpdateStabilityStatus(currency, 1.0, 1.5, 1.0, /*block_time=*/1 + 2 * OConsensus::StabilizationConfig::UNSTABLE_SECONDS, 0);
    }
    static void MakeStable(const std::string& currency, int height) { g_stabilization_mining.UpdateStabilityStatus(currency, 1.0, 1.0, 1.0, /*block_time=*/0, height); }

    int64_t TipTime() { return WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip()->GetBlockTime()); }

    //! Ten new water prices (1.00) and ten new exchange rates for a currency, dated at the tip, so
    //! that the blocks that follow calculate its average: `rate` 1.0 is on target, 1.5 is 50% away,
    //! which is the state MakeStable and MakeDue set by hand.
    int m_measured{0};
    void Measured(const std::string& fiat, double rate)
    {
        const int64_t when{TipTime()};
        for (int i = 0; i < 10; ++i) {
            OMeasurement::WaterPriceMeasurement w;
            w.measurement_id = (HashWriter{} << std::string{"a water price"} << fiat << m_measured++).GetSHA256();
            w.currency_code = fiat;
            w.price = 1'000'000;
            w.price_per_liter = 1'000'000;
            w.timestamp = when;
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(w.measurement_id, w));
            OMeasurement::ExchangeRateMeasurement e;
            e.measurement_id = (HashWriter{} << std::string{"an exchange rate"} << fiat << m_measured++).GetSHA256();
            e.from_currency = "O" + fiat;
            e.to_currency = fiat;
            e.exchange_rate = rate;
            e.timestamp = when;
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(e.measurement_id, e));
        }
    }

    int Height() { return WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveHeight()); }
    CAmount Subsidy(int height) const { return GetBlockSubsidy(height, Params().GetConsensus()); }

    //! A block on the tip, as the node's miner builds it (the miner tests its own block).
    std::shared_ptr<CBlock> NewBlock()
    {
        node::BlockAssembler::Options options;
        options.coinbase_output_script = MINER;
        auto block = std::make_shared<CBlock>(
            node::BlockAssembler{m_node.chainman->ActiveChainstate(), m_node.mempool.get(), options}.CreateNewBlock()->block);
        return Finish(block);
    }

    std::shared_ptr<CBlock> Finish(std::shared_ptr<CBlock> block)
    {
        node::RegenerateCommitments(*block, *m_node.chainman);
        while (!CheckProofOfWork(block->GetHash(), block->nBits, Params().GetConsensus())) ++block->nNonce;
        return block;
    }

    //! The same block with its reward transaction changed.
    std::shared_ptr<CBlock> Changed(const CBlock& block, const std::function<void(CMutableTransaction&)>& change)
    {
        auto copy = std::make_shared<CBlock>(block);
        CMutableTransaction coinbase{*copy->vtx[0]};
        change(coinbase);
        copy->vtx[0] = MakeTransactionRef(std::move(coinbase));
        return Finish(copy);
    }

    //! "" when the chain would accept the block on its tip, otherwise the reason it gives.
    std::string Verdict(const CBlock& block)
    {
        LOCK(cs_main);
        BlockValidationState state;
        if (TestBlockValidity(state, Params(), m_node.chainman->ActiveChainstate(), block,
                              m_node.chainman->ActiveChain().Tip(), /*fCheckPOW=*/true, /*fCheckMerkleRoot=*/true)) return "";
        return state.GetRejectReason();
    }

    //! Hand the block to the node. True if the tip moved to it.
    bool Submit(const std::shared_ptr<CBlock>& block)
    {
        bool new_block{false};
        m_node.chainman->ProcessNewBlock(block, /*force_processing=*/true, /*min_pow_checked=*/true, &new_block);
        LOCK(m_node.chainman->GetMutex());
        return m_node.chainman->ActiveChain().Tip()->GetBlockHash() == block->GetHash();
    }

    void DisconnectTip()
    {
        CBlockIndex* tip{WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip())};
        BlockValidationState state;
        BOOST_REQUIRE_MESSAGE(m_node.chainman->ActiveChainstate().InvalidateBlock(state, tip), state.ToString());
        m_removed = tip;
    }
    void ReconnectTip()
    {
        {
            LOCK(cs_main);
            m_node.chainman->ActiveChainstate().ResetBlockFailureFlags(m_removed);
        }
        BlockValidationState state;
        BOOST_REQUIRE_MESSAGE(m_node.chainman->ActiveChainstate().ActivateBestChain(state), state.ToString());
    }

    //! The unspent coin of an output of the active chain, if there is one.
    std::optional<Coin> CoinOf(const COutPoint& outpoint)
    {
        LOCK(cs_main);
        return m_node.chainman->ActiveChainstate().CoinsTip().GetCoin(outpoint);
    }

    //! Every payment of the block's mint is an unspent coin of its amount (or none is, when `present` is false).
    void CheckMintCoins(const CBlock& block, bool present)
    {
        const CoinbaseMint mint{ReadCoinbaseMint(block.vtx[0]->vout)};
        const Txid txid{block.vtx[0]->GetHash()};
        int payments{0};
        for (size_t i = 0; i < block.vtx[0]->vout.size(); ++i) {
            if (!mint.is_mint[i] || block.vtx[0]->vout[i].nValue == 0) continue; // the marker creates no coin
            ++payments;
            const auto coin{CoinOf(COutPoint{txid, static_cast<uint32_t>(i)})};
            BOOST_CHECK_EQUAL(coin.has_value(), present);
            if (present && coin.has_value()) {
                BOOST_CHECK_EQUAL(coin->out.nValue, block.vtx[0]->vout[i].nValue);
                BOOST_CHECK(coin->IsCoinBase()); // waits 100 blocks before it can be spent, like the miner's
            }
        }
        BOOST_CHECK(payments > 0);
    }
};

std::vector<CTxOut> Outputs(std::initializer_list<std::pair<CAmount, CScript>> list)
{
    std::vector<CTxOut> out;
    for (const auto& [value, script] : list) out.emplace_back(value, script);
    return out;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_coinbase_mint_tests, OCoinbaseMintSetup)

// ---------------------------------------------------------------------------
// The layout, read from the reward transaction alone.
// ---------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(the_marker_is_read_back)
{
    std::string currency;
    uint32_t count{0};
    BOOST_CHECK(OConsensus::ReadMintMarker(MintMarkerScript("OEUR", 3), currency, count) == MintMarkerKind::MARKER);
    BOOST_CHECK_EQUAL(currency, "OEUR");
    BOOST_CHECK_EQUAL(count, 3U);
    BOOST_CHECK(OConsensus::ReadMintMarker(MintMarkerScript("OUSD", 5000), currency, count) == MintMarkerKind::MARKER);
    BOOST_CHECK_EQUAL(count, 5000U);

    // Ordinary outputs, the witness commitment included.
    BOOST_CHECK(OConsensus::ReadMintMarker(MINER, currency, count) == MintMarkerKind::NOT_A_MARKER);
    BOOST_CHECK(OConsensus::ReadMintMarker(CScript() << OP_RETURN << std::vector<unsigned char>(36, 0xaa), currency, count) == MintMarkerKind::NOT_A_MARKER);
    BOOST_CHECK(OConsensus::ReadMintMarker(CScript(), currency, count) == MintMarkerKind::NOT_A_MARKER);

    // Starts like a marker and is not one.
    const std::vector<unsigned char> tag{'O', 'M', 'N', 'T'};
    const std::vector<unsigned char> four{1, 0, 0, 0};
    const auto code = [](const std::string& s) { return std::vector<unsigned char>(s.begin(), s.end()); };
    BOOST_CHECK(OConsensus::ReadMintMarker(CScript() << OP_RETURN << tag, currency, count) == MintMarkerKind::MALFORMED);                                   // nothing after the tag
    BOOST_CHECK(OConsensus::ReadMintMarker(CScript() << OP_RETURN << tag << code("OEUR"), currency, count) == MintMarkerKind::MALFORMED);                  // no count
    BOOST_CHECK(OConsensus::ReadMintMarker(CScript() << OP_RETURN << tag << code("OEUR") << four << OP_1, currency, count) == MintMarkerKind::MALFORMED);  // something after
    BOOST_CHECK(OConsensus::ReadMintMarker(CScript() << OP_RETURN << tag << code("oeur") << four, currency, count) == MintMarkerKind::MALFORMED);          // not a currency code
    BOOST_CHECK(OConsensus::ReadMintMarker(CScript() << OP_RETURN << tag << code("OEURXXXXX") << four, currency, count) == MintMarkerKind::MALFORMED);     // too long
    BOOST_CHECK(OConsensus::ReadMintMarker(CScript() << OP_RETURN << tag << code("OEUR") << std::vector<unsigned char>{1, 0}, currency, count) == MintMarkerKind::MALFORMED); // count not on 4 bytes
}

BOOST_AUTO_TEST_CASE(the_mint_is_read_from_the_outputs)
{
    // The miner's output, the mint of two currencies, the witness commitment.
    const std::vector<CTxOut> vout{Outputs({
        {700, MINER},
        {0, MintMarkerScript("OEUR", 2)}, {60, PAY_A}, {40, PAY_B},
        {0, MintMarkerScript("OJPY", 1)}, {25, PAY_A},
        {0, CScript() << OP_RETURN << std::vector<unsigned char>(36, 0xaa)},
    })};
    const CoinbaseMint mint{ReadCoinbaseMint(vout)};
    BOOST_CHECK(mint.well_formed);
    BOOST_CHECK_EQUAL(mint.total, 125);
    BOOST_CHECK_EQUAL(mint.miner_value, 700);
    BOOST_CHECK((mint.is_mint == std::vector<bool>{false, true, true, true, true, true, false}));
    BOOST_REQUIRE_EQUAL(mint.groups.size(), 2U);
    BOOST_CHECK(mint.groups[0] == std::make_pair(std::string{"OEUR"}, uint32_t{2}));
    BOOST_CHECK(mint.groups[1] == std::make_pair(std::string{"OJPY"}, uint32_t{1}));
    BOOST_CHECK((mint.outputs == std::vector<CTxOut>(vout.begin() + 1, vout.begin() + 6)));

    // The same run, built from the payments.
    BOOST_CHECK((OConsensus::BuildMintOutputs({{"OEUR", Outputs({{60, PAY_A}, {40, PAY_B}})}, {"OXXX", {}}, {"OJPY", Outputs({{25, PAY_A}})}}) == mint.outputs));

    // No mint at all is well formed too.
    const CoinbaseMint none{ReadCoinbaseMint(Outputs({{700, MINER}, {5, PAY_A}}))};
    BOOST_CHECK(none.well_formed && none.outputs.empty() && none.total == 0);
    BOOST_CHECK_EQUAL(none.miner_value, 705);
}

BOOST_AUTO_TEST_CASE(a_badly_formed_mint_is_recognised)
{
    const auto bad = [](std::initializer_list<std::pair<CAmount, CScript>> list) { return !ReadCoinbaseMint(Outputs(list)).well_formed; };
    BOOST_CHECK(!bad({{700, MINER}, {0, MintMarkerScript("OEUR", 1)}, {60, PAY_A}}));
    BOOST_CHECK(bad({{700, MINER}, {0, MintMarkerScript("OEUR", 2)}, {60, PAY_A}}));                                            // announces more payments than there are
    BOOST_CHECK(bad({{700, MINER}, {0, MintMarkerScript("OEUR", 0)}}));                                                         // a group without payment
    BOOST_CHECK(bad({{700, MINER}, {1, MintMarkerScript("OEUR", 1)}, {60, PAY_A}}));                                            // a marker holding value
    BOOST_CHECK(bad({{700, MINER}, {0, MintMarkerScript("OEUR", 1)}, {0, PAY_A}}));                                             // an empty payment
    BOOST_CHECK(bad({{700, MINER}, {0, MintMarkerScript("OEUR", 1)}, {-5, PAY_A}}));
    BOOST_CHECK(bad({{700, MINER}, {0, MintMarkerScript("OEUR", 1)}, {0, MintMarkerScript("OJPY", 1)}, {5, PAY_A}}));           // a marker where a payment is announced
    BOOST_CHECK(bad({{0, MintMarkerScript("OEUR", 1)}, {60, PAY_A}, {700, MINER}, {0, MintMarkerScript("OJPY", 1)}, {5, PAY_A}})); // two runs
    BOOST_CHECK(bad({{0, MintMarkerScript("OEUR", 1)}, {60, PAY_A}, {0, MintMarkerScript("OEUR", 1)}, {5, PAY_A}}));            // the same currency twice
    BOOST_CHECK(bad({{700, MINER}, {0, CScript() << OP_RETURN << std::vector<unsigned char>{'O', 'M', 'N', 'T'}}}));            // a broken marker

    // More payments than a block's mint may hold, in one group or in two.
    std::vector<CTxOut> big{Outputs({{0, MintMarkerScript("OEUR", OConsensus::MINT_OUTPUTS_PER_BLOCK + 1)}})};
    big.insert(big.end(), OConsensus::MINT_OUTPUTS_PER_BLOCK + 1, CTxOut{1, PAY_A});
    BOOST_CHECK(!ReadCoinbaseMint(big).well_formed);
    std::vector<CTxOut> two{Outputs({{0, MintMarkerScript("OEUR", OConsensus::MINT_OUTPUTS_PER_BLOCK)}})};
    two.insert(two.end(), OConsensus::MINT_OUTPUTS_PER_BLOCK, CTxOut{1, PAY_A});
    BOOST_CHECK(ReadCoinbaseMint(two).well_formed); // exactly the limit
    two.emplace_back(0, MintMarkerScript("OJPY", 1));
    two.emplace_back(1, PAY_A);
    BOOST_CHECK(!ReadCoinbaseMint(two).well_formed);
}

BOOST_AUTO_TEST_CASE(the_check_gives_its_reason)
{
    const std::vector<CTxOut> mint_outputs{Outputs({{0, MintMarkerScript("OEUR", 2)}, {60, PAY_A}, {40, PAY_B}})};
    const auto reason = [&](std::vector<CTxOut> vout, const std::vector<CTxOut>* expected) {
        CMutableTransaction tx;
        tx.vin.resize(1);
        tx.vout = std::move(vout);
        CoinbaseMint mint;
        std::string why;
        return OConsensus::CheckCoinbaseMint(CTransaction{tx}, expected, mint, why) ? std::string{"ok"} : why;
    };
    const std::vector<CTxOut> none;
    std::vector<CTxOut> with_mint{Outputs({{700, MINER}})};
    with_mint.insert(with_mint.end(), mint_outputs.begin(), mint_outputs.end());

    BOOST_CHECK_EQUAL(reason(with_mint, &mint_outputs), "ok");
    BOOST_CHECK_EQUAL(reason(Outputs({{700, MINER}}), &none), "ok");
    BOOST_CHECK_EQUAL(reason(Outputs({{700, MINER}}), &mint_outputs), "bad-o-mint-missing");
    BOOST_CHECK_EQUAL(reason(with_mint, &none), "bad-o-mint-unexpected");
    const std::vector<CTxOut> other{Outputs({{0, MintMarkerScript("OEUR", 2)}, {61, PAY_A}, {39, PAY_B}})};
    BOOST_CHECK_EQUAL(reason(with_mint, &other), "bad-o-mint-mismatch");
    // Nothing to compare with (a block already applied): the form only.
    BOOST_CHECK_EQUAL(reason(with_mint, nullptr), "ok");
    BOOST_CHECK_EQUAL(reason(Outputs({{700, MINER}, {0, MintMarkerScript("OEUR", 2)}, {60, PAY_A}}), nullptr), "bad-o-mint-malformed");
    BOOST_CHECK_EQUAL(reason(Outputs({{700, MINER}, {0, MintMarkerScript("OEUR", 2)}, {60, PAY_A}}), &mint_outputs), "bad-o-mint-malformed");
}

// ---------------------------------------------------------------------------
// On a chain.
// ---------------------------------------------------------------------------

// From the block where a mint is due the node still builds a block, the block
// carries the mint in its reward transaction, the chain accepts it, the
// recipients hold their coins, and taking the block off the chain takes the
// coins back.
BOOST_AUTO_TEST_CASE(the_mint_travels_in_the_reward_transaction)
{
    AddUsers(3);
    BOOST_CHECK(g_stabilization_mining.ExpectedMintOutputs(*NewBlock(), 4).empty()); // nothing due yet
    MakeDue("OEUR");

    const auto block{NewBlock()}; // the miner tests its own block: this threw "bad-txns-vin-empty" before
    const int height{4};
    BOOST_CHECK_EQUAL(block->vtx.size(), 1U); // no transaction of its own for the mint
    const CoinbaseMint mint{ReadCoinbaseMint(block->vtx[0]->vout)};
    BOOST_REQUIRE(mint.well_formed);
    BOOST_REQUIRE_EQUAL(mint.groups.size(), 1U);
    BOOST_CHECK_EQUAL(mint.groups[0].first, "OEUR");
    BOOST_CHECK_EQUAL(mint.groups[0].second, 3U);
    // The amount is the formula's, whole; the miner has exactly the subsidy.
    const CAmount due{g_stabilization_mining.CalculateCoinsForCurrency("OEUR", *block, height)};
    BOOST_CHECK(due > 0);
    BOOST_CHECK_EQUAL(mint.total, due);
    BOOST_CHECK_EQUAL(mint.miner_value, Subsidy(height));
    BOOST_CHECK_EQUAL(block->vtx[0]->GetValueOut(), Subsidy(height) + due);
    // Computed again from the finished block, the mint is the same: the mint
    // the block carries does not count in the volume the mint is computed from.
    BOOST_CHECK((g_stabilization_mining.ExpectedMintOutputs(*block, height) == mint.outputs));
    const auto without{Changed(*block, [&](CMutableTransaction& coinbase) {
        coinbase.vout.erase(coinbase.vout.begin() + 1, coinbase.vout.begin() + 1 + mint.outputs.size());
    })};
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetTransactionVolumeInCurrency("OEUR", *block),
                      g_stabilization_mining.GetTransactionVolumeInCurrency("OEUR", *without));

    BOOST_CHECK_EQUAL(Verdict(*block), "");
    BOOST_CHECK(!OConsensus::OBlockStateApplied(block->GetHash()));
    BOOST_REQUIRE(Submit(block));
    BOOST_CHECK_EQUAL(Height(), height);
    BOOST_CHECK(OConsensus::OBlockStateApplied(block->GetHash()));
    CheckMintCoins(*block, /*present=*/true);
    auto history{g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000)};
    BOOST_REQUIRE_EQUAL(history.size(), 1U);
    BOOST_CHECK(history[0].tx_id == block->vtx[0]->GetHash().ToUint256()); // the transaction that carries it
    BOOST_CHECK_EQUAL(history[0].coins_created, due);

    DisconnectTip();
    BOOST_CHECK_EQUAL(Height(), height - 1);
    CheckMintCoins(*block, /*present=*/false);
    BOOST_CHECK(g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000).empty());
    BOOST_CHECK(!OConsensus::OBlockStateApplied(block->GetHash()));

    ReconnectTip();
    BOOST_CHECK_EQUAL(Height(), height);
    CheckMintCoins(*block, /*present=*/true);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000).size(), 1U);
}

// While the currency stays unstable every block carries a mint, as long as new
// measurements keep coming (without them its average is not calculated any
// more, and the first block applied would end the mint). Two blocks in a
// row carry the same payments; they are two transactions, and both exist.
BOOST_AUTO_TEST_CASE(two_blocks_in_a_row_each_carry_their_mint)
{
    AddUsers(1); // one recipient: both blocks pay the same person the same amount
    MakeDue("OEUR");
    Measured("USD", 1.0);
    Measured("EUR", 1.5);
    const auto first{NewBlock()};
    BOOST_REQUIRE(Submit(first));
    const auto second{NewBlock()};
    BOOST_REQUIRE(Submit(second));
    BOOST_CHECK_EQUAL(Height(), 5);

    const CoinbaseMint mint1{ReadCoinbaseMint(first->vtx[0]->vout)}, mint2{ReadCoinbaseMint(second->vtx[0]->vout)};
    BOOST_REQUIRE(!mint1.outputs.empty());
    BOOST_CHECK((mint1.outputs == mint2.outputs));
    BOOST_CHECK(first->vtx[0]->GetHash() != second->vtx[0]->GetHash());
    CheckMintCoins(*first, /*present=*/true);
    CheckMintCoins(*second, /*present=*/true);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000).size(), 2U);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetTotalCoinsCreated("OEUR"), mint1.total + mint2.total);
}

// What the chain refuses.
BOOST_AUTO_TEST_CASE(a_block_with_another_mint_is_refused)
{
    AddUsers(3);
    MakeDue("OEUR");
    const auto block{NewBlock()};
    const CoinbaseMint mint{ReadCoinbaseMint(block->vtx[0]->vout)};
    BOOST_REQUIRE_EQUAL(mint.groups.size(), 1U);
    BOOST_REQUIRE_EQUAL(mint.groups[0].second, 3U);
    // Outputs: 0 the miner, 1 the marker, 2..4 the payments, then the witness commitment.
    BOOST_REQUIRE(mint.is_mint[1] && mint.is_mint[4] && !mint.is_mint[0]);
    const auto verdict = [&](const std::function<void(CMutableTransaction&)>& change) { return Verdict(*Changed(*block, change)); };

    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction&) {}), ""); // unchanged
    // The mint left out.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout.erase(cb.vout.begin() + 1, cb.vout.begin() + 5); }), "bad-o-mint-missing");
    // One unit more, or less, to a recipient.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout[2].nValue += 1; }), "bad-o-mint-mismatch");
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout[2].nValue -= 1; }), "bad-o-mint-mismatch");
    // A recipient replaced by the miner.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout[3].scriptPubKey = MINER; }), "bad-o-mint-mismatch");
    // Two payments exchanged, when they differ.
    if (block->vtx[0]->vout[2] != block->vtx[0]->vout[4]) {
        BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { std::swap(cb.vout[2], cb.vout[4]); }), "bad-o-mint-mismatch");
    }
    // A recipient dropped, the marker adjusted.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) {
        cb.vout.erase(cb.vout.begin() + 4);
        cb.vout[1].scriptPubKey = MintMarkerScript("OEUR", 2);
    }), "bad-o-mint-mismatch");
    // The mint attributed to another currency.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout[1].scriptPubKey = MintMarkerScript("OJPY", 3); }), "bad-o-mint-mismatch");
    // A marker that announces more payments than follow.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout[1].scriptPubKey = MintMarkerScript("OEUR", 9); }), "bad-o-mint-malformed");
    // The miner takes one unit more than fees + subsidy; the mint does not raise his limit.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout[0].nValue += 1; }), "bad-cb-amount");
    // The miner adds an output of his own next to a correct mint.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout.insert(cb.vout.begin() + 1, CTxOut{1, MINER}); }), "bad-cb-amount");
    // The miner's own reward counts in the volume the mint is computed from
    // (the placeholder of issue #8), so changing it changes the mint due.
    BOOST_CHECK_EQUAL(verdict([](CMutableTransaction& cb) { cb.vout[0].nValue -= 10; }), "bad-o-mint-mismatch");
}

BOOST_AUTO_TEST_CASE(a_mint_that_is_not_due_is_refused)
{
    AddUsers(3);
    MakeStable("OUSD", 0);
    MakeStable("OEUR", 0);
    const auto block{NewBlock()};
    BOOST_CHECK(ReadCoinbaseMint(block->vtx[0]->vout).outputs.empty());
    BOOST_CHECK_EQUAL(Verdict(*block), "");
    const auto with_mint{Changed(*block, [](CMutableTransaction& cb) {
        cb.vout.emplace_back(0, MintMarkerScript("OEUR", 1));
        cb.vout.emplace_back(1000, MINER);
    })};
    BOOST_CHECK_EQUAL(Verdict(*with_mint), "bad-o-mint-unexpected");
    BOOST_CHECK(!Submit(with_mint));
    BOOST_CHECK_EQUAL(Height(), 3);
}

// A block this node has accepted is read again at startup (and connected again
// after an unclean stop). The state its mint was computed from is gone by
// then, so the mint is not computed a second time.
BOOST_AUTO_TEST_CASE(a_block_already_accepted_is_read_again_without_recomputing)
{
    AddUsers(3);
    MakeDue("OEUR");
    Measured("USD", 1.0);
    Measured("EUR", 1.5);
    for (int i = 0; i < 3; ++i) BOOST_REQUIRE(Submit(NewBlock()));
    BOOST_REQUIRE_EQUAL(Height(), 6);
    BOOST_REQUIRE_EQUAL(g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000).size(), 3U); // each of the three carries a mint
    // The currency has recovered since: computed now, no mint would be due.
    MakeStable("OEUR", 6);

    LOCK(cs_main);
    Chainstate& chainstate{m_node.chainman->ActiveChainstate()};
    const VerifyDBResult result{CVerifyDB{m_node.chainman->GetNotifications()}.VerifyDB(
        chainstate, Params().GetConsensus(), chainstate.CoinsTip(), /*nCheckLevel=*/4, /*nCheckDepth=*/4)};
    BOOST_CHECK_MESSAGE(result == VerifyDBResult::SUCCESS, "the node refuses, at startup, blocks it accepted");
}

// The largest mint fits in a block: with more users than a block's mint can
// pay, the payments stop at the limit, the whole amount is still paid, and the
// chain accepts the block.
BOOST_AUTO_TEST_CASE(the_largest_mint_fits_in_a_block)
{
    AddUsers(OConsensus::MINT_OUTPUTS_PER_BLOCK + 200);
    MakeDue("OEUR");
    MakeDue("OJPY");
    Measured("USD", 1.0);
    Measured("EUR", 1.5);
    Measured("JPY", 1.5);
    const int height{4};

    // Two currencies cause a mint: each has half of the payments.
    const auto two{NewBlock()};
    const CoinbaseMint mint2{ReadCoinbaseMint(two->vtx[0]->vout)};
    BOOST_REQUIRE(mint2.well_formed);
    BOOST_REQUIRE_EQUAL(mint2.groups.size(), 2U);
    BOOST_CHECK_EQUAL(mint2.groups[0].second, static_cast<uint32_t>(OConsensus::MINT_OUTPUTS_PER_BLOCK / 2));
    BOOST_CHECK_EQUAL(mint2.groups[1].second, static_cast<uint32_t>(OConsensus::MINT_OUTPUTS_PER_BLOCK / 2));
    BOOST_CHECK_EQUAL(mint2.total, g_stabilization_mining.CalculateCoinsForCurrency("OEUR", *two, height) +
                                   g_stabilization_mining.CalculateCoinsForCurrency("OJPY", *two, height));
    BOOST_CHECK_EQUAL(Verdict(*two), "");
    BOOST_REQUIRE(Submit(two));
    // One block, one reward transaction, two currencies: a record for each.
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000).size(), 1U);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStabilizationHistory("OJPY", 0, 1000).size(), 1U);

    // One currency: all of them.
    MakeStable("OJPY", 0);
    const auto one{NewBlock()};
    const CoinbaseMint mint1{ReadCoinbaseMint(one->vtx[0]->vout)};
    BOOST_REQUIRE_EQUAL(mint1.groups.size(), 1U);
    BOOST_CHECK_EQUAL(mint1.groups[0].second, static_cast<uint32_t>(OConsensus::MINT_OUTPUTS_PER_BLOCK));
    BOOST_CHECK_EQUAL(mint1.total, g_stabilization_mining.CalculateCoinsForCurrency("OEUR", *one, height + 1));

    // The room the miner sets aside covers it.
    CMutableTransaction only_mint;
    only_mint.vout = mint1.outputs;
    BOOST_CHECK(static_cast<int64_t>(GetTransactionWeight(CTransaction{only_mint})) <= OConsensus::MINT_RESERVED_WEIGHT);
    BOOST_CHECK(static_cast<int64_t>(WITNESS_SCALE_FACTOR * GetLegacySigOpCount(CTransaction{only_mint})) <= OConsensus::MINT_RESERVED_SIGOPS_COST);
    BOOST_CHECK(OConsensus::MINT_RESERVED_WEIGHT < MAX_BLOCK_WEIGHT / 2);
    BOOST_CHECK(OConsensus::MINT_RESERVED_SIGOPS_COST < MAX_BLOCK_SIGOPS_COST / 2);

    BOOST_REQUIRE(Submit(one));
    BOOST_CHECK_EQUAL(Height(), height + 1);
}

// ---------------------------------------------------------------------------
// No limit on the amount of a mint (decided 13 December 2026).
//
// The inherited code holds every amount under 21 trillion O (MAX_MONEY), the
// total of a transaction included. A mint travels in the reward transaction,
// so a mint above that could not be put in a block, and while it was due no
// block could be built at all.
// ---------------------------------------------------------------------------
namespace {
//! What a block's mint may reach: a limit of the 64-bit number format, not of the rule.
constexpr CAmount BLOCK_MINT_CEILING{9'000'000'000'000'000'000};

//! OUSD stable; the given currency away from its reference by `gap` (1.0 = 100%), for longer than the waiting period.
void MakeDueWithGap(const std::string& currency, double gap)
{
    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.0, 1.0, /*block_time=*/0, 0);
    g_stabilization_mining.UpdateStabilityStatus(currency, 1.0, 1.0 + gap, 1.0, /*block_time=*/1, 0);
    g_stabilization_mining.UpdateStabilityStatus(currency, 1.0, 1.0 + gap, 1.0, /*block_time=*/1 + 2 * OConsensus::StabilizationConfig::UNSTABLE_SECONDS, 0);
}

//! The payments of a mint added up per recipient, in order of first appearance.
std::vector<std::pair<CScript, CAmount>> PerRecipient(const std::vector<CTxOut>& outputs)
{
    std::vector<std::pair<CScript, CAmount>> sums;
    for (const CTxOut& out : outputs) {
        if (out.nValue == 0) continue; // a marker
        auto it{std::find_if(sums.begin(), sums.end(), [&](const auto& s) { return s.first == out.scriptPubKey; })};
        if (it == sums.end()) sums.emplace_back(out.scriptPubKey, out.nValue); else it->second += out.nValue;
    }
    return sums;
}
} // namespace

// A share larger than one payment can hold is paid as several payments to the
// same recipient; the block is built, accepted, removed and taken back.
BOOST_AUTO_TEST_CASE(a_mint_too_large_for_one_payment_is_paid_in_several)
{
    AddUsers(2);
    const CAmount volume{g_stabilization_mining.GetTransactionVolumeInCurrency("OEUR", *NewBlock())};
    BOOST_REQUIRE(volume > 0);
    MakeDueWithGap("OEUR", 5.5 * static_cast<double>(MAX_MONEY) / static_cast<double>(volume));
    const int height{4};

    std::shared_ptr<CBlock> block;
    std::string why;
    try { block = NewBlock(); } catch (const std::exception& e) { why = e.what(); }
    BOOST_REQUIRE_MESSAGE(block, "the node cannot build a block while this mint is due: " << why);

    const CAmount due{g_stabilization_mining.CalculateCoinsForCurrency("OEUR", *block, height)};
    BOOST_CHECK(due > 5 * MAX_MONEY && due < 6 * MAX_MONEY);
    const CoinbaseMint mint{ReadCoinbaseMint(block->vtx[0]->vout)};
    BOOST_REQUIRE(mint.well_formed);
    BOOST_REQUIRE_EQUAL(mint.groups.size(), 1U);
    BOOST_CHECK_EQUAL(mint.total, due); // the formula, whole
    for (const CTxOut& out : mint.outputs) BOOST_CHECK(MoneyRange(out.nValue)); // each payment can be spent
    // Two recipients, half each (to one unit), three payments each.
    const auto shares{PerRecipient(mint.outputs)};
    BOOST_REQUIRE_EQUAL(shares.size(), 2U);
    BOOST_CHECK_EQUAL(shares[0].second + shares[1].second, due);
    BOOST_CHECK(shares[0].second - shares[1].second >= 0 && shares[0].second - shares[1].second <= 1);
    BOOST_CHECK_EQUAL(mint.groups[0].second, 6U);
    BOOST_CHECK_EQUAL(mint.miner_value, Subsidy(height)); // the miner has the subsidy and nothing of the mint
    BOOST_CHECK_EQUAL(block->vtx[0]->GetValueOut(), Subsidy(height) + due);
    BOOST_CHECK((g_stabilization_mining.ExpectedMintOutputs(*block, height) == mint.outputs));

    BOOST_CHECK_EQUAL(Verdict(*block), "");
    BOOST_REQUIRE(Submit(block));
    BOOST_CHECK_EQUAL(Height(), height);
    CheckMintCoins(*block, /*present=*/true);

    // A recipient spends the payments one transaction at a time: one payment
    // of 21 trillion O is accepted as an input, two in one transaction are not.
    {
        const Txid txid{block->vtx[0]->GetHash()};
        std::vector<uint32_t> full;
        for (uint32_t i = 0; i < block->vtx[0]->vout.size(); ++i) {
            if (mint.is_mint[i] && block->vtx[0]->vout[i].nValue == MAX_MONEY) full.push_back(i);
        }
        BOOST_REQUIRE(full.size() >= 2);
        LOCK(cs_main);
        const CCoinsViewCache& view{m_node.chainman->ActiveChainstate().CoinsTip()};
        CMutableTransaction one;
        one.vin.emplace_back(COutPoint{txid, full[0]});
        one.vout.emplace_back(MAX_MONEY - 1000, CScript() << OP_TRUE);
        TxValidationState state_one;
        CAmount fee{0};
        BOOST_CHECK(Consensus::CheckTxInputs(CTransaction{one}, state_one, view, height + COINBASE_MATURITY, fee));
        BOOST_CHECK_EQUAL(fee, 1000);
        CMutableTransaction two{one};
        two.vin.emplace_back(COutPoint{txid, full[1]});
        TxValidationState state_two;
        BOOST_CHECK(!Consensus::CheckTxInputs(CTransaction{two}, state_two, view, height + COINBASE_MATURITY, fee));
        BOOST_CHECK_EQUAL(state_two.GetRejectReason(), "bad-txns-inputvalues-outofrange");
    }

    DisconnectTip();
    BOOST_CHECK_EQUAL(Height(), height - 1);
    CheckMintCoins(*block, /*present=*/false);
    ReconnectTip();
    BOOST_CHECK_EQUAL(Height(), height);
    CheckMintCoins(*block, /*present=*/true);
}

// However large the gap, the mint stops at what a block can carry, and the
// chain goes on: 90 quadrillion O, in at most 5,000 payments.
BOOST_AUTO_TEST_CASE(a_mint_stops_at_what_a_block_can_carry)
{
    AddUsers(1000);
    MakeDueWithGap("OEUR", 1e300);
    const int height{4};

    std::shared_ptr<CBlock> block;
    std::string why;
    try { block = NewBlock(); } catch (const std::exception& e) { why = e.what(); }
    BOOST_REQUIRE_MESSAGE(block, "the node cannot build a block while this mint is due: " << why);

    BOOST_CHECK_EQUAL(g_stabilization_mining.CalculateCoinsForCurrency("OEUR", *block, height), BLOCK_MINT_CEILING);
    const CoinbaseMint mint{ReadCoinbaseMint(block->vtx[0]->vout)};
    BOOST_REQUIRE(mint.well_formed);
    BOOST_REQUIRE_EQUAL(mint.groups.size(), 1U);
    BOOST_CHECK_EQUAL(mint.total, BLOCK_MINT_CEILING);
    BOOST_CHECK(mint.groups[0].second <= static_cast<uint32_t>(OConsensus::MINT_OUTPUTS_PER_BLOCK));
    for (const CTxOut& out : mint.outputs) BOOST_CHECK(MoneyRange(out.nValue));
    // 4,285 payments of 21 trillion O are needed whoever receives them: the
    // other 715 of the 5,000 are the number of recipients.
    const auto shares{PerRecipient(mint.outputs)};
    BOOST_CHECK_EQUAL(shares.size(), 715U);
    CAmount low{shares[0].second}, high{shares[0].second}, sum{0};
    for (const auto& [script, amount] : shares) { low = std::min(low, amount); high = std::max(high, amount); sum += amount; }
    BOOST_CHECK(high - low <= 1);
    BOOST_CHECK_EQUAL(sum, BLOCK_MINT_CEILING);
    BOOST_CHECK_EQUAL(mint.miner_value, Subsidy(height));

    BOOST_CHECK_EQUAL(Verdict(*block), "");
    BOOST_REQUIRE(Submit(block));
    CheckMintCoins(*block, /*present=*/true);
    DisconnectTip();
    CheckMintCoins(*block, /*present=*/false);
    ReconnectTip();
    CheckMintCoins(*block, /*present=*/true);

    // The node still builds and accepts a block after it. (That one carries no mint: no
    // measurement is stored here, so the block above could not calculate the average again.)
    std::shared_ptr<CBlock> next;
    try { next = NewBlock(); } catch (const std::exception& e) { why = e.what(); }
    BOOST_REQUIRE_MESSAGE(next, "no block after it: " << why);
    BOOST_REQUIRE(Submit(next));
    BOOST_CHECK_EQUAL(Height(), height + 1);
}

// Two currencies at the ceiling in the same block share it equally.
BOOST_AUTO_TEST_CASE(two_currencies_share_what_a_block_can_carry)
{
    AddUsers(10);
    MakeDueWithGap("OEUR", 1e300);
    MakeDueWithGap("OJPY", 1e300);
    const int height{4};

    std::shared_ptr<CBlock> block;
    std::string why;
    try { block = NewBlock(); } catch (const std::exception& e) { why = e.what(); }
    BOOST_REQUIRE_MESSAGE(block, "the node cannot build a block while these mints are due: " << why);

    const CoinbaseMint mint{ReadCoinbaseMint(block->vtx[0]->vout)};
    BOOST_REQUIRE(mint.well_formed);
    BOOST_REQUIRE_EQUAL(mint.groups.size(), 2U);
    BOOST_CHECK_EQUAL(mint.total, BLOCK_MINT_CEILING);
    // What is due in the block, all currencies together, stays a number too.
    BOOST_CHECK_EQUAL(g_stabilization_mining.CalculateStabilizationCoins(*block, height), BLOCK_MINT_CEILING);
    // Each group: its marker, then its payments.
    size_t at{0};
    for (const auto& [currency, count] : mint.groups) {
        BOOST_CHECK(count <= static_cast<uint32_t>(OConsensus::MINT_OUTPUTS_PER_BLOCK / 2));
        CAmount group_total{0};
        for (size_t j = at + 1; j <= at + count; ++j) group_total += mint.outputs[j].nValue;
        BOOST_CHECK_MESSAGE(group_total == BLOCK_MINT_CEILING / 2, currency << " mints " << group_total);
        at += count + 1;
    }
    BOOST_CHECK_EQUAL(Verdict(*block), "");
    BOOST_REQUIRE(Submit(block));
    CheckMintCoins(*block, /*present=*/true);
}

// A block whose reward transaction totals more than 21 trillion O without a
// mint being due is still refused, and so is one where the miner takes a
// payment of the mint.
BOOST_AUTO_TEST_CASE(a_large_reward_transaction_without_its_mint_is_refused)
{
    AddUsers(2);
    const auto plain{NewBlock()};
    const auto inflated{Changed(*plain, [](CMutableTransaction& coinbase) {
        for (int i = 0; i < 3; ++i) coinbase.vout.emplace_back(MAX_MONEY, MINER);
    })};
    BOOST_CHECK_EQUAL(Verdict(*inflated), "bad-cb-amount"); // before the change: refused earlier, as badly formed
    BOOST_CHECK(!Submit(inflated));
    BOOST_CHECK_EQUAL(Height(), 3);
}

// The inherited limit still holds everywhere else: for an ordinary
// transaction and for each output of a reward transaction. The reward
// transaction itself stops at what a block's mint may reach plus the room of
// one ordinary amount for the miner.
BOOST_AUTO_TEST_CASE(the_inherited_limit_holds_everywhere_else)
{
    const auto reason{[](const CMutableTransaction& tx) {
        TxValidationState state;
        return CheckTransaction(CTransaction{tx}, state) ? std::string{} : state.GetRejectReason();
    }};
    CMutableTransaction ordinary;
    ordinary.vin.emplace_back(COutPoint{Txid::FromUint256(uint256{1}), 0});
    ordinary.vout.emplace_back(MAX_MONEY, PAY_A);
    BOOST_CHECK_EQUAL(reason(ordinary), "");
    BOOST_CHECK_EQUAL(CTransaction{ordinary}.GetValueOut(), MAX_MONEY);
    ordinary.vout.emplace_back(1, PAY_A);
    BOOST_CHECK_EQUAL(reason(ordinary), "bad-txns-txouttotal-toolarge");
    BOOST_CHECK_THROW(CTransaction{ordinary}.GetValueOut(), std::runtime_error);

    CMutableTransaction reward;
    reward.vin.emplace_back(COutPoint{});
    reward.vin[0].scriptSig = CScript() << 5 << OP_0;
    reward.vout.emplace_back(MAX_MONEY + 1, PAY_A);
    BOOST_REQUIRE(CTransaction{reward}.IsCoinBase());
    BOOST_CHECK_EQUAL(reason(reward), "bad-txns-vout-toolarge");
    BOOST_CHECK_THROW(CTransaction{reward}.GetValueOut(), std::runtime_error);
    // 4,286 outputs of 21 trillion O are under the total a reward transaction may reach; 4,287 are above it.
    reward.vout.assign(4286, CTxOut{MAX_MONEY, PAY_A});
    BOOST_CHECK_EQUAL(reason(reward), "");
    BOOST_CHECK_EQUAL(CTransaction{reward}.GetValueOut(), 4286 * MAX_MONEY);
    reward.vout.emplace_back(MAX_MONEY, PAY_A);
    BOOST_CHECK_EQUAL(reason(reward), "bad-txns-txouttotal-toolarge");
    BOOST_CHECK_THROW(CTransaction{reward}.GetValueOut(), std::runtime_error);

    // A mint read from the outputs: at the ceiling it is well formed, one unit above it is not.
    std::vector<CTxOut> vout{CTxOut{700, MINER}, CTxOut{0, MintMarkerScript("OEUR", 4286)}};
    for (int i = 0; i < 4285; ++i) vout.emplace_back(MAX_MONEY, PAY_A);
    vout.emplace_back(BLOCK_MINT_CEILING - 4285 * MAX_MONEY, PAY_A);
    const CoinbaseMint at_ceiling{ReadCoinbaseMint(vout)};
    BOOST_CHECK(at_ceiling.well_formed);
    BOOST_CHECK_EQUAL(at_ceiling.total, BLOCK_MINT_CEILING);
    vout.back().nValue += 1;
    BOOST_CHECK(!ReadCoinbaseMint(vout).well_formed);
}

// The recipients of a mint are born in the currencies measured as stable. A
// currency whose average cannot be calculated is not one of them (decided 16
// December 2026), and an unstable currency in that case is not minted.
BOOST_AUTO_TEST_CASE(the_users_of_a_currency_that_is_not_calculated_receive_nothing)
{
    AddUsers(3); // born in OUSD
    MakeDue("OEUR");
    const auto block{NewBlock()};
    const int height{4};
    BOOST_CHECK(!g_stabilization_mining.ExpectedMintOutputs(*block, height).empty());

    // The currency of the recipients is not calculated any more: nobody to pay, no mint.
    g_stabilization_mining.MarkAverageNotCalculated("OUSD");
    BOOST_CHECK(!g_stabilization_mining.GetStabilityStatus("OUSD")->IsStable());
    BOOST_CHECK(g_stabilization_mining.ExpectedMintOutputs(*block, height).empty());
    BOOST_CHECK(OConsensus::ShouldTriggerStabilization(*block, height)); // OEUR is still due

    // Stable again: paid again.
    MakeStable("OUSD", 4);
    BOOST_CHECK(!g_stabilization_mining.ExpectedMintOutputs(*block, height).empty());

    // The unstable currency is not calculated any more: nothing is due, nothing is created.
    g_stabilization_mining.MarkAverageNotCalculated("OEUR");
    const auto info{*g_stabilization_mining.GetStabilityStatus("OEUR")};
    BOOST_CHECK(!info.IsUnstable());
    BOOST_CHECK_EQUAL(info.unstable_since_time, 0);
    BOOST_CHECK(info.stability_ratio == 0.5); // the last calculated gap stays in the record
    BOOST_CHECK(!OConsensus::IsMintDue(info));
    BOOST_CHECK(!OConsensus::ShouldTriggerStabilization(*block, height));
    BOOST_CHECK_EQUAL(g_stabilization_mining.CalculateStabilizationCoins(*block, height), 0);
    BOOST_CHECK(g_stabilization_mining.ExpectedMintOutputs(*block, height).empty());

    // Marking again, or marking a currency that was never judged, writes nothing.
    const auto before{g_stabilization_mining.GetAllStabilityStatus().size()};
    g_stabilization_mining.MarkAverageNotCalculated("OEUR");
    g_stabilization_mining.MarkAverageNotCalculated("OJPY");
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetAllStabilityStatus().size(), before);
    BOOST_CHECK(!g_stabilization_mining.GetStabilityStatus("OJPY").has_value());
    // A currency marked inactive stays so.
    g_stabilization_mining.MarkCurrencyInactive("OGBP", 4);
    g_stabilization_mining.MarkAverageNotCalculated("OGBP");
    BOOST_CHECK(g_stabilization_mining.GetStabilityStatus("OGBP")->IsInactive());
}

BOOST_AUTO_TEST_SUITE_END()
