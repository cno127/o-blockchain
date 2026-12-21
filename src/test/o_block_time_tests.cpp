// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// What a block writes must be the same on every node. So block processing
// judges every date against the time of the block, never against the clock of
// the node; a query writes nothing to the shared databases; and computing the
// stabilization payments a block must carry changes nothing, however often it
// is done.
//
// Found by the second-model review of 12 December 2026:
//  - an invitation was stored as expired or not, and a measurement accepted or
//    not, by the node's clock;
//  - asking for a user's status wrote "expired" into the identity database;
//  - every computation of the expected stabilization payments added to the
//    history and to the totals, stamped with the node's clock.

#include <chain.h>
#include <chainparams.h>
#include <consensus/brightid_integration.h>
#include <consensus/o_block_undo.h>
#include <consensus/o_coinbase_pay.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_tx_validation.h>
#include <consensus/stabilization_consensus.h>
#include <consensus/stabilization_mining.h>
#include <consensus/validation.h>
#include <hash.h>
#include <key.h>
#include <measurement/measurement_system.h>
#include <measurement/o_block_invitations.h>
#include <measurement/o_block_payments.h>
#include <measurement/o_measurement_db.h>
#include <node/miner.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/o_container.h>
#include <primitives/o_sign.h>
#include <primitives/o_transactions.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <addresstype.h>
#include <coins.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <limits>

#include <functional>
#include <map>
#include <set>

#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using OConsensus::g_stabilization_mining;

constexpr int64_t DAY{24 * 60 * 60};
const std::string USER_KEY{"block_time_test_user"};

struct OBlockTimeSetup : public TestingSetup {
    std::unique_ptr<OConsensus::CIdentityUserDB> m_previous_identity_db;
    std::unique_ptr<OMeasurement::CMeasurementDB> m_previous_measurement_db;
    CPubKey m_user;
    std::map<CPubKey, CKey> m_keys; //!< the secret keys of the users AddUser made
    COutPoint m_spendable;   //!< coinbase output of block 1, an OP_TRUE script
    CAmount m_spendable_value{0};

    explicit OBlockTimeSetup(TestOpts opts = {}) : TestingSetup{ChainType::REGTEST, opts}
    {
        m_previous_identity_db = std::move(OConsensus::g_brightid_db);
        m_previous_measurement_db = std::move(OMeasurement::g_measurement_db);
        OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        OMeasurement::g_measurement_db = std::make_unique<OMeasurement::CMeasurementDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        g_stabilization_mining.ClearMemoryForTest();

        m_user = AddUser(USER_KEY, /*expires=*/4000000000);

        // 101 blocks: the coinbase of block 1 can be spent in block 102.
        for (int i = 0; i < 101; ++i) {
            const auto block{NewBlock({})};
            BOOST_REQUIRE(Submit(block));
            if (i == 0) {
                m_spendable = COutPoint{block->vtx[0]->GetHash(), 0};
                m_spendable_value = block->vtx[0]->vout[0].nValue;
            }
        }
        BOOST_REQUIRE_EQUAL(Height(), 101);
    }

    ~OBlockTimeSetup()
    {
        SetMockTime(0);
        g_stabilization_mining.ClearMemoryForTest();
        OConsensus::g_brightid_db = std::move(m_previous_identity_db);
        OMeasurement::g_measurement_db = std::move(m_previous_measurement_db);
    }

    //! A verified user born in the United States whose verification runs until `expires`.
    CPubKey AddUser(const std::string& address, int64_t expires)
    {
        const CKey secret{GenerateRandomKey()};
        const CPubKey key{secret.GetPubKey()};
        m_keys[key] = secret;
        VerifiedUser user;
        user.brightid_address = address;
        user.context_id = "USA:OUSD";
        user.status = BrightIDStatus::VERIFIED;
        user.verification_timestamp = 1700000000;
        user.expiration_timestamp = expires;
        user.is_active = true;
        BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(address, user));
        BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(address, HexStr(key)));
        return key;
    }

    int Height() { return WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveHeight()); }
    int64_t TipTime() { return WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip()->GetBlockTime()); }

    std::pair<uint256, uint256> StateHashes() const
    {
        return {OConsensus::g_brightid_db->GetStateHash(), OMeasurement::g_measurement_db->GetStateHash()};
    }

    OTransactions::CMeasurementInviteData Invite(const uint256& invite_id, const CPubKey& user, int64_t created, int64_t expires) const
    {
        OTransactions::CMeasurementInviteData data;
        data.invite_id = invite_id;
        data.invited_user = user;
        data.measurement_type = 0x02;
        data.currency_code = "USD";
        data.created_at = created;
        data.expires_at = expires;
        data.block_height = 102;
        BOOST_REQUIRE(data.IsValid());
        return data;
    }

    OTransactions::CWaterPriceMeasurementData Water(const uint256& invite_id, const CPubKey& user, int64_t when) const
    {
        OTransactions::CWaterPriceMeasurementData data;
        data.currency_code = "USD";
        data.price = 1500000;
        data.measurer = user;
        data.timestamp = when;
        data.invite_id = invite_id;
        data.proof_type = "url";
        data.proof_data = "https://example.org/water-1l";
        Sign(data);
        BOOST_REQUIRE(data.IsValid());
        return data;
    }

    //! Sign a measurement with the key of the measurer it names (a user AddUser made). To be done
    //! again after any change to the measurement.
    template <typename Data>
    void Sign(Data& data) const
    {
        BOOST_REQUIRE(OTransactions::SignOMessageHash(m_keys.at(data.measurer.GetPubKey()), data.GetHash(), data.signature));
    }

    //! The invitation as block processing would have stored it earlier.
    void StoreInvite(const uint256& invite_id, const CPubKey& user, int64_t expires)
    {
        OMeasurement::MeasurementInvite invite;
        invite.invite_id = invite_id;
        invite.invited_user = user;
        invite.type = OMeasurement::MeasurementType::WATER_PRICE;
        invite.currency_code = "USD";
        invite.created_at = expires - DAY; // an online answer is in time until `expires`
        invite.expires_at = expires;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(invite_id, invite));
    }

    //! A transaction spending the mature coinbase and carrying one O message.
    CMutableTransaction Carry(const CScript& message) const
    {
        CMutableTransaction tx;
        tx.vin.emplace_back(m_spendable);
        tx.vout.emplace_back(0, message);
        tx.vout.emplace_back(m_spendable_value - 10000, CScript() << OP_TRUE);
        return tx;
    }

    //! The invitations carried by a block's reward transaction, in order.
    std::vector<OTransactions::CMeasurementInviteData> CoinbaseInvitations(const CBlock& block) const
    {
        std::vector<OTransactions::CMeasurementInviteData> invitations;
        for (const CTxOut& output : block.vtx[0]->vout) {
            OTransactions::CMeasurementInviteData data;
            if (OTransactions::CMeasurementInviteData::FromScript(output.scriptPubKey, data)) invitations.push_back(data);
        }
        return invitations;
    }

    //! A block on the tip holding the given transactions, dated `block_time` when given.
    std::shared_ptr<CBlock> NewBlock(const std::vector<CMutableTransaction>& txs, int64_t block_time = 0)
    {
        node::BlockAssembler::Options options;
        options.coinbase_output_script = CScript() << OP_TRUE;
        auto block = std::make_shared<CBlock>(
            node::BlockAssembler{m_node.chainman->ActiveChainstate(), m_node.mempool.get(), options}.CreateNewBlock()->block);
        for (const auto& tx : txs) block->vtx.push_back(MakeTransactionRef(tx));
        if (block_time != 0) block->nTime = static_cast<uint32_t>(block_time);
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

    //! Take the tip off the chain, then put it back: the node processes the same block again.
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
    CBlockIndex* m_removed{nullptr};
};

} // namespace

namespace {
//! Transactions that each spend the change of the one before, so that several
//! can follow each other in one block or over several blocks.
struct SpendChain {
    COutPoint coin;
    CAmount value;
    CMutableTransaction Carry(const CScript& message)
    {
        CMutableTransaction tx;
        tx.vin.emplace_back(coin);
        tx.vout.emplace_back(0, message);
        value -= 10000;
        tx.vout.emplace_back(value, CScript() << OP_TRUE);
        coin = COutPoint{tx.GetHash(), 1};
        return tx;
    }
};
constexpr int64_t HOUR{60 * 60};
} // namespace

BOOST_FIXTURE_TEST_SUITE(o_block_time_tests, OBlockTimeSetup)

// The same block, processed by a node whose clock is on time and by a node
// whose clock is a month ahead, writes the same thing.
BOOST_AUTO_TEST_CASE(an_invitation_is_stored_alike_whatever_the_clock)
{
    const int64_t block_time{TipTime() + 600};
    const auto before{StateHashes()};

    SetMockTime(block_time);
    const auto block{NewBlock({}, block_time)};
    BOOST_REQUIRE(!CoinbaseInvitations(*block).empty());
    const uint256 invite_id{CoinbaseInvitations(*block)[0].invite_id}; // drawn by the block for the user
    BOOST_REQUIRE(Submit(block));
    const auto stored_on_time{OMeasurement::g_measurement_db->ReadInvite(invite_id)};
    BOOST_REQUIRE(stored_on_time.has_value());
    BOOST_CHECK(!stored_on_time->is_expired);
    const auto on_time{StateHashes()};
    BOOST_CHECK(on_time != before);

    DisconnectTip();
    BOOST_REQUIRE(StateHashes() == before);

    SetMockTime(block_time + 30 * DAY); // past the invitation's expiry
    ReconnectTip();
    BOOST_REQUIRE_EQUAL(Height(), 102);
    const auto stored_late{OMeasurement::g_measurement_db->ReadInvite(invite_id)};
    BOOST_REQUIRE(stored_late.has_value());
    BOOST_CHECK(!stored_late->is_expired);
    BOOST_CHECK_MESSAGE(StateHashes() == on_time, "a node with a late clock stored something else for the same block");
}

// A measurement whose invitation was still valid at the time of its block is
// accepted by a node that processes the block a month later (a node catching
// up with the chain, for instance).
BOOST_AUTO_TEST_CASE(a_measurement_is_accepted_by_the_time_of_its_block)
{
    const int64_t block_time{TipTime() + 600};
    const uint256 invite_id{uint256::ONE};
    StoreInvite(invite_id, m_user, /*expires=*/block_time + DAY);
    const auto water{Water(invite_id, m_user, block_time - 50)};

    SetMockTime(block_time + 30 * DAY);
    BOOST_REQUIRE(Submit(NewBlock({Carry(water.ToScript())}, block_time)));
    BOOST_CHECK_MESSAGE(OMeasurement::g_measurement_db->ReadWaterPrice(water.GetHash()).has_value(),
                        "the measurement was refused because of the node's clock");
}

// The other way round: an invitation that has expired by the time of the block
// is refused, even on a node whose clock is behind.
BOOST_AUTO_TEST_CASE(an_expired_invitation_is_refused_by_the_time_of_the_block)
{
    const int64_t expires{TipTime() + DAY};
    const uint256 invite_id{uint256::ONE};
    StoreInvite(invite_id, m_user, expires);
    const auto water{Water(invite_id, m_user, expires - 50)};
    const CTransaction tx{Carry(water.ToScript())};

    SetMockTime(expires - 1000); // this node's clock says: not expired yet
    const auto kind{OMeasurement::MeasurementType::WATER_PRICE};
    BOOST_CHECK(OConsensus::ValidateMeasurementInvitation(invite_id, m_user, kind, "USD", "", /*block_time=*/expires));     // the last second
    BOOST_CHECK(!OConsensus::ValidateMeasurementInvitation(invite_id, m_user, kind, "USD", "", /*block_time=*/expires + 1));
    BOOST_CHECK(!OConsensus::ProcessWaterPriceMeasurement(water, tx, 102, /*block_time=*/expires + 1));
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadWaterPrice(water.GetHash()).has_value());
    BOOST_CHECK(OConsensus::ProcessWaterPriceMeasurement(water, tx, 102, /*block_time=*/expires));
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadWaterPrice(water.GetHash()).has_value());

    // Somebody else's invitation stays refused.
    const CPubKey other{AddUser("block_time_other_user", 4000000000)};
    BOOST_CHECK(!OConsensus::ValidateMeasurementInvitation(invite_id, other, kind, "USD", "", /*block_time=*/expires));
}

// A verification that has run out by the time of the block does not count,
// whatever the clock of the node says.
BOOST_AUTO_TEST_CASE(a_verification_counts_until_it_runs_out_by_block_time)
{
    const int64_t runs_out{TipTime() + DAY};
    const CPubKey user{AddUser("block_time_short_user", runs_out)};

    SetMockTime(runs_out + 30 * DAY); // clock: long expired
    BOOST_CHECK(OConsensus::IsMeasurerVerified(user, /*block_time=*/runs_out - 1));
    BOOST_CHECK(OConsensus::IsMeasurerVerified(user, /*block_time=*/runs_out));
    SetMockTime(runs_out - 30 * DAY); // clock: far from expired
    BOOST_CHECK(!OConsensus::IsMeasurerVerified(user, /*block_time=*/runs_out + 1));
    BOOST_CHECK(OConsensus::IsMeasurerVerified(m_user, /*block_time=*/runs_out + 1)); // another user, still verified
    BOOST_CHECK(!OConsensus::IsMeasurerVerified(GenerateRandomKey().GetPubKey(), runs_out - 1)); // unknown key

    // An invitation for that user is stored before, refused after.
    const auto early{Invite(uint256::ONE, user, runs_out - 100, runs_out + DAY)};
    const CTransaction tx{Carry(early.ToScript())};
    BOOST_CHECK(!OConsensus::ProcessMeasurementInvite(early, tx, 102, /*block_time=*/runs_out + 1));
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(uint256::ONE).has_value());
    BOOST_CHECK(OConsensus::ProcessMeasurementInvite(early, tx, 102, /*block_time=*/runs_out));
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(uint256::ONE).has_value());

    // The rule in one place, also used to let a run-out verification be renewed.
    VerifiedUser record{*OConsensus::g_brightid_db->ReadUser("block_time_short_user")};
    BOOST_CHECK(OConsensus::VerificationRunsAt(record, runs_out));
    BOOST_CHECK(!OConsensus::VerificationRunsAt(record, runs_out + 1));
}

// Asking for a user's status answers "expired" and writes nothing.
BOOST_AUTO_TEST_CASE(a_status_query_writes_nothing)
{
    const int64_t runs_out{TipTime() + DAY};
    AddUser("block_time_short_user", runs_out);
    const auto before{StateHashes()};

    SetMockTime(runs_out + 10);
    const auto answer{g_brightid_integration.GetUserStatus("block_time_short_user")};
    BOOST_REQUIRE(answer.has_value());
    BOOST_CHECK(answer->status == BrightIDStatus::EXPIRED);
    BOOST_CHECK(!answer->is_active);
    BOOST_CHECK_MESSAGE(StateHashes() == before, "a query changed the identity database");
    BOOST_CHECK(OConsensus::g_brightid_db->ReadUser("block_time_short_user")->status == BrightIDStatus::VERIFIED);

    SetMockTime(runs_out - 10);
    BOOST_CHECK(g_brightid_integration.GetUserStatus("block_time_short_user")->status == BrightIDStatus::VERIFIED);
}

// Computing the stabilization payments a block must carry changes nothing,
// however often it is done. The history is kept once, for a block that joined
// the chain, dated with the block's time, and removed when the block leaves.
BOOST_AUTO_TEST_CASE(computing_the_expected_payments_changes_nothing)
{
    for (int i = 0; i < 11; ++i) AddUser("block_time_recipient_" + std::string(1, static_cast<char>('a' + i)), 4000000000);
    // The block is built first: while a currency is unstable the node cannot
    // build a block at all (a mint cannot be carried by a block yet, issue #16).
    const auto block{NewBlock({})};
    g_stabilization_mining.UpdateStabilityStatus("OUSD", 1.0, 1.0, 1.0, /*block_time=*/0, 0);
    g_stabilization_mining.UpdateStabilityStatus("OEUR", 1.0, 1.5, 1.0, /*block_time=*/1, 0);
    g_stabilization_mining.UpdateStabilityStatus("OEUR", 1.0, 1.5, 1.0, /*block_time=*/1 + 2 * OConsensus::StabilizationConfig::UNSTABLE_SECONDS, 0);
    const int height{102};

    const auto first{g_stabilization_mining.CreateStabilizationTransactions(*block, height)};
    BOOST_REQUIRE_EQUAL(first.size(), 1U);
    const auto second{g_stabilization_mining.CreateStabilizationTransactions(*block, height)};
    const auto third{OConsensus::g_stabilization_consensus_validator.CalculateExpectedStabilizationTransactions(*block, height)};
    BOOST_REQUIRE_EQUAL(second.size(), 1U);
    BOOST_REQUIRE_EQUAL(third.size(), 1U);
    BOOST_CHECK(first[0].GetHash() == second[0].GetHash());
    BOOST_CHECK(first[0].GetHash() == third[0].GetHash());
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStatistics().total_transactions, 0);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStatistics().total_coins_created, 0);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetTotalCoinsCreated("OEUR"), 0);
    BOOST_CHECK(g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000).empty());

    // The block joins the chain (the step the node runs once the block is accepted).
    CAmount paid{0};
    for (const auto& out : first[0].vout) paid += out.nValue;
    const uint256 hash{block->GetHash()};
    const int64_t block_time{TipTime() + 600};
    CBlockIndex index;
    index.nHeight = height;
    index.nTime = static_cast<uint32_t>(block_time);
    index.phashBlock = &hash;
    SetMockTime(block_time + 30 * DAY);
    BOOST_REQUIRE(OConsensus::ApplyOBlockState(*block, &index));
    auto history{g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000)};
    BOOST_REQUIRE_EQUAL(history.size(), 1U);
    BOOST_CHECK(history[0].tx_id == block->vtx[0]->GetHash().ToUint256()); // the reward transaction of the block (issue #16)
    BOOST_CHECK_EQUAL(history[0].timestamp, block_time); // not the node's clock
    BOOST_CHECK_EQUAL(history[0].coins_created, paid);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStatistics().total_transactions, 1);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetTotalCoinsCreated("OEUR"), paid);

    // The same block applied again (after an unclean stop) is counted once.
    BOOST_REQUIRE(OConsensus::ApplyOBlockState(*block, &index));
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStatistics().total_transactions, 1);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStatistics().total_coins_created, paid);

    // The block leaves the chain.
    BOOST_REQUIRE(OConsensus::UndoOBlockState(hash));
    BOOST_CHECK(g_stabilization_mining.GetStabilizationHistory("OEUR", 0, 1000).empty());
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStatistics().total_transactions, 0);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStatistics().total_coins_created, 0);
    BOOST_CHECK_EQUAL(g_stabilization_mining.GetStatistics().total_recipients, 0);
}

// An invitation is for one kind of measurement and, when it names a currency,
// for that currency. (Only the invited user, the expiry and "used" were
// checked: an invitation drawn for one currency let its holder submit a water
// price for any other, or an exchange rate.)
BOOST_AUTO_TEST_CASE(an_invitation_covers_one_kind_and_one_currency)
{
    const int64_t expires{TipTime() + DAY};
    const uint256 invite_id{uint256{7}};
    StoreInvite(invite_id, m_user, expires); // a water price in USD

    // A water price in another currency: refused, nothing stored.
    auto euro{Water(invite_id, m_user, expires - 50)};
    euro.currency_code = "EUR";
    Sign(euro);
    BOOST_REQUIRE(euro.IsValid());
    BOOST_CHECK(!OConsensus::ProcessWaterPriceMeasurement(euro, CTransaction{Carry(euro.ToScript())}, 102, expires));
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadWaterPrice(euro.GetHash()).has_value());

    // An exchange rate under a water price invitation: refused, nothing stored.
    OTransactions::CExchangeRateMeasurementData rate;
    rate.from_currency = "OUSD";
    rate.to_currency = "USD";
    rate.exchange_rate = 1500000;
    rate.measurer = m_user;
    rate.timestamp = expires - 50;
    rate.invite_id = invite_id;
    rate.proof_data = "https://example.org/ousd-usd";
    Sign(rate);
    BOOST_REQUIRE(rate.IsValid());
    const size_t rates_before{OMeasurement::g_measurement_db->GetExchangeRateCount()};
    BOOST_CHECK(!OConsensus::ProcessExchangeRateMeasurement(rate, CTransaction{Carry(rate.ToScript())}, 102, expires));
    BOOST_CHECK_EQUAL(OMeasurement::g_measurement_db->GetExchangeRateCount(), rates_before);

    // What the invitation was made for: accepted.
    const auto dollar{Water(invite_id, m_user, expires - 50)};
    BOOST_CHECK(OConsensus::ProcessWaterPriceMeasurement(dollar, CTransaction{Carry(dollar.ToScript())}, 102, expires));
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadWaterPrice(dollar.GetHash()).has_value());

    // An exchange rate invitation for the dollar covers OUSD -> USD, the O
    // currency and its fiat currency being one lane.
    OMeasurement::MeasurementInvite for_rate;
    for_rate.invite_id = uint256{8};
    for_rate.invited_user = m_user;
    for_rate.type = OMeasurement::MeasurementType::EXCHANGE_RATE;
    for_rate.currency_code = "USD";
    for_rate.created_at = expires - DAY;
    for_rate.expires_at = expires;
    BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(for_rate.invite_id, for_rate));
    rate.invite_id = for_rate.invite_id;
    Sign(rate);
    BOOST_CHECK(OConsensus::ProcessExchangeRateMeasurement(rate, CTransaction{Carry(rate.ToScript())}, 102, expires));
    BOOST_CHECK_EQUAL(OMeasurement::g_measurement_db->GetExchangeRateCount(), rates_before + 1);
}

// A litre of water costs thousands of units in many currencies (about 5,000
// rupiah, 10,000 dong, 50,000 Lebanese pounds). The limit on a carried price
// was 1,000 fiat units: no price could ever be submitted for them.
BOOST_AUTO_TEST_CASE(a_water_price_of_thousands_of_fiat_units_is_valid)
{
    auto water{Water(uint256{9}, m_user, TipTime())};
    water.currency_code = "IDR";
    water.price = 5'000 * int64_t{1'000'000}; // 5,000 rupiah, in millionths
    BOOST_CHECK(water.IsValid());
    water.currency_code = "LBP";
    water.price = 50'000 * int64_t{1'000'000};
    BOOST_CHECK(water.IsValid());
    // Still refused: nothing, a negative price.
    water.price = 0;
    BOOST_CHECK(!water.IsValid());
    water.price = -1;
    BOOST_CHECK(!water.IsValid());
}

// A water price measured on a bottle that is not a liter, in a block: the
// record keeps what was paid and for what, and the price of one liter.
BOOST_AUTO_TEST_CASE(a_bottle_that_is_not_a_liter_is_stored_per_liter)
{
    const int64_t block_time{TipTime() + 600};
    StoreInvite(uint256{21}, m_user, /*expires=*/block_time + DAY);
    StoreInvite(uint256{22}, m_user, /*expires=*/block_time + DAY);
    StoreInvite(uint256{23}, m_user, /*expires=*/block_time + DAY);
    SetMockTime(block_time);

    // 1.69 for 33.8 US fluid ounces (0.99958 L).
    auto us_bottle{Water(uint256{21}, m_user, block_time - 50)};
    us_bottle.price = 1'690'000;
    us_bottle.container_quantity = 33'800;
    us_bottle.container_unit = static_cast<uint8_t>(OTransactions::ContainerUnit::US_FLUID_OUNCE);
    Sign(us_bottle);
    BOOST_REQUIRE(us_bottle.IsValid());
    // 1.425 for 950 mL.
    auto metric_bottle{Water(uint256{22}, m_user, block_time - 40)};
    metric_bottle.price = 1'425'000;
    metric_bottle.container_quantity = 950'000;
    metric_bottle.container_unit = static_cast<uint8_t>(OTransactions::ContainerUnit::MILLILITER);
    Sign(metric_bottle);
    BOOST_REQUIRE(metric_bottle.IsValid());
    // Half a liter: not the container measured.
    auto half_liter{Water(uint256{23}, m_user, block_time - 30)};
    half_liter.container_quantity = 500;
    BOOST_REQUIRE(!half_liter.IsValid());

    // Three transactions in one block, each spending the change of the one before.
    const CMutableTransaction first{Carry(us_bottle.ToScript())};
    CMutableTransaction second{Carry(metric_bottle.ToScript())};
    second.vin[0].prevout = COutPoint{first.GetHash(), 1};
    second.vout[1].nValue -= 10000;
    CMutableTransaction third{Carry(half_liter.ToScript())};
    third.vin[0].prevout = COutPoint{second.GetHash(), 1};
    third.vout[1].nValue -= 20000;
    BOOST_REQUIRE(Submit(NewBlock({first, second, third}, block_time)));

    const auto us_record{OMeasurement::g_measurement_db->ReadWaterPrice(us_bottle.GetHash())};
    BOOST_REQUIRE(us_record.has_value());
    BOOST_CHECK_EQUAL(us_record->price, 1'690'000);
    BOOST_CHECK_EQUAL(us_record->price_per_liter, 1'690'701);
    BOOST_CHECK_EQUAL(us_record->volume_unit, "US fl oz");
    BOOST_CHECK_EQUAL(us_record->volume_microliters, 999'585); // 0.999585 L
    BOOST_CHECK(std::abs(us_record->volume - 33.8) < 1e-9);
    const auto metric_record{OMeasurement::g_measurement_db->ReadWaterPrice(metric_bottle.GetHash())};
    BOOST_REQUIRE(metric_record.has_value());
    BOOST_CHECK_EQUAL(metric_record->price_per_liter, 1'500'000);
    BOOST_CHECK_EQUAL(metric_record->volume_unit, "mL");
    BOOST_CHECK_EQUAL(metric_record->volume_microliters, 950'000);
    // The block is valid; the half liter is skipped like any measurement the rules do not accept.
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadWaterPrice(half_liter.GetHash()).has_value());

    // (Written as validated here: how a measurement gets its validations is told at the end of this file.)
    for (const uint256& id : {us_bottle.GetHash(), metric_bottle.GetHash()}) {
        auto record{*OMeasurement::g_measurement_db->ReadWaterPrice(id)};
        record.is_validated = true;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(id, record));
    }
    // The average of the two is per liter: (1.690701 + 1.5) / 2.
    const auto average{OMeasurement::g_measurement_system.GetAverageWaterPriceWithConfidenceAt("USD", 7, block_time)};
    BOOST_REQUIRE(average.has_value());
    BOOST_CHECK_MESSAGE(std::abs(average->value - 1.5953505) < 1e-9, "the average is " + std::to_string(average->value));
}

// ---------------------------------------------------------------------------
// An invitation serves once, and has a time to answer (decided 13 December
// 2026: 24 hours for an online measurement, 72 hours for an offline one).
//
// Before: an invitation was never marked used, so one invitation carried any
// number of measurements; and it lasted as long as whoever wrote it said.
// ---------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(an_invitation_serves_once)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    BOOST_REQUIRE(!CoinbaseInvitations(*inviting).empty());
    const uint256 invite_id{CoinbaseInvitations(*inviting)[0].invite_id}; // the water price invitation the block draws for the user
    BOOST_REQUIRE(Submit(inviting));
    BOOST_REQUIRE(OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value());
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invite_id)->is_used);

    // Two measurements with the same invitation in one block: the first one counts.
    auto first{Water(invite_id, m_user, t0 + 100)};
    auto second{Water(invite_id, m_user, t0 + 101)};
    second.price = 1'600'000;
    Sign(second);
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(first.ToScript()), chain.Carry(second.ToScript())}, t0 + 600)));
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadWaterPrice(first.GetHash()).has_value());
    BOOST_CHECK_MESSAGE(!OMeasurement::g_measurement_db->ReadWaterPrice(second.GetHash()).has_value(),
                        "a second measurement in the same block was accepted with the same invitation");
    BOOST_CHECK_MESSAGE(OMeasurement::g_measurement_db->ReadInvite(invite_id)->is_used, "the invitation is not marked used");
    const auto used{StateHashes()};

    // The block leaves the chain: the invitation can serve again. It comes back: used again.
    DisconnectTip();
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadWaterPrice(first.GetHash()).has_value());
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invite_id)->is_used);
    ReconnectTip();
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(invite_id)->is_used);
    BOOST_CHECK(StateHashes() == used);

    // A later block: the invitation has served.
    auto third{Water(invite_id, m_user, t0 + 700)};
    third.price = 1'700'000;
    Sign(third);
    const size_t water_prices{OMeasurement::g_measurement_db->GetWaterPriceCount()};
    SetMockTime(t0 + 1200);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(third.ToScript())}, t0 + 1200)));
    BOOST_CHECK_MESSAGE(!OMeasurement::g_measurement_db->ReadWaterPrice(third.GetHash()).has_value(),
                        "a measurement in a later block was accepted with an invitation that had served");
    BOOST_CHECK_EQUAL(OMeasurement::g_measurement_db->GetWaterPriceCount(), water_prices);
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(invite_id)->is_used);
}

// The time to answer runs from the block that carries the invitation.
BOOST_AUTO_TEST_CASE(an_online_answer_has_24_hours_and_an_offline_one_72)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    const auto offline{[&](OTransactions::CWaterPriceMeasurementData data) {
        data.proof_type = "gps_photo";
        data.proof_data = "48.8566,2.3522,9f86d081884c7d65";
        Sign(data);
        BOOST_REQUIRE(data.IsValid());
        return data;
    }};
    // Five eligible users: one block draws a water price invitation for each.
    for (int n = 2; n <= 5; ++n) AddUser("provider:user" + std::to_string(n), /*expires=*/4000000000);
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    std::vector<std::pair<uint256, CPubKey>> water_invitations;
    for (const auto& invitation : CoinbaseInvitations(*inviting)) {
        if (invitation.measurement_type == 0x02) water_invitations.emplace_back(invitation.invite_id, invitation.invited_user.GetPubKey());
    }
    BOOST_REQUIRE_EQUAL(water_invitations.size(), 5U);
    BOOST_REQUIRE(Submit(inviting));
    //! The answer of the n-th invited user, with the invitation drawn for them.
    const auto answer{[&](int n, int64_t when) { return Water(water_invitations[n].first, water_invitations[n].second, when); }};
    const auto stored{[](const OTransactions::CWaterPriceMeasurementData& data) {
        return OMeasurement::g_measurement_db->ReadWaterPrice(data.GetHash()).has_value();
    }};

    // Online (a link as proof): the 24th hour is the last.
    const auto online_in_time{answer(0, t0 + 23 * HOUR)};
    SetMockTime(t0 + 24 * HOUR);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(online_in_time.ToScript())}, t0 + 24 * HOUR)));
    BOOST_CHECK(stored(online_in_time));

    // One second later an online answer is late; an offline one (a picture and a place) is not.
    const auto online_late{answer(1, t0 + 24 * HOUR)};
    const auto offline_in_time{offline(answer(2, t0 + 24 * HOUR))};
    SetMockTime(t0 + 24 * HOUR + 1);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(online_late.ToScript()), chain.Carry(offline_in_time.ToScript())}, t0 + 24 * HOUR + 1)));
    BOOST_CHECK_MESSAGE(!stored(online_late), "an online measurement was accepted more than 24 hours after its invitation");
    BOOST_CHECK(stored(offline_in_time));

    // Offline: the 72nd hour is the last.
    const auto offline_last_second{offline(answer(3, t0 + 71 * HOUR))};
    SetMockTime(t0 + 72 * HOUR);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(offline_last_second.ToScript())}, t0 + 72 * HOUR)));
    BOOST_CHECK(stored(offline_last_second));
    const auto offline_late{offline(answer(4, t0 + 72 * HOUR))};
    SetMockTime(t0 + 72 * HOUR + 1);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(offline_late.ToScript())}, t0 + 72 * HOUR + 1)));
    BOOST_CHECK_MESSAGE(!stored(offline_late), "an offline measurement was accepted more than 72 hours after its invitation");
    // The invitation that was answered late online can still be answered offline, in time: it had not served.
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(water_invitations[1].first)->is_used);
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(water_invitations[4].first)->is_used);
}

// Nobody invites (decided 13 December 2026): the invitations of a block are the
// ones its reward transaction carries. An invitation carried by an ordinary
// transaction is not stored, and no measurement can use it.
BOOST_AUTO_TEST_CASE(an_invitation_carried_by_a_transaction_invites_nobody)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    const uint256 invite_id{uint256{51}};
    SetMockTime(t0);
    const auto block{NewBlock({chain.Carry(Invite(invite_id, m_user, /*created=*/t0, /*expires=*/t0 + DAY).ToScript())}, t0)};
    BOOST_REQUIRE(Submit(block)); // the transaction is a valid one: the block is accepted
    BOOST_CHECK_MESSAGE(!OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value(),
                        "an invitation carried by an ordinary transaction was stored");
    // The invitations the block drew are stored all the same.
    BOOST_REQUIRE_EQUAL(CoinbaseInvitations(*block).size(), 2U);
    for (const auto& drawn : CoinbaseInvitations(*block)) {
        BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(drawn.invite_id).has_value());
    }

    const auto water{Water(invite_id, m_user, t0 + 100)};
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(water.ToScript())}, t0 + 600)));
    BOOST_CHECK_MESSAGE(!OMeasurement::g_measurement_db->ReadWaterPrice(water.GetHash()).has_value(),
                        "a measurement was accepted with an invitation sent by a transaction");
}

// An exchange rate has a link as proof: it is an online measurement, with 24
// hours to answer; and its invitation serves once too.
BOOST_AUTO_TEST_CASE(an_exchange_rate_is_an_online_answer_and_uses_its_invitation)
{
    const auto rate{[&](const uint256& invite_id, int64_t when) {
        OTransactions::CExchangeRateMeasurementData data;
        data.from_currency = "OUSD";
        data.to_currency = "USD";
        data.exchange_rate = 1'000'000;
        data.measurer = m_user;
        data.timestamp = when;
        data.invite_id = invite_id;
        data.proof_data = "https://example.org/ousd-usd";
        Sign(data);
        BOOST_REQUIRE(data.IsValid());
        return data;
    }};
    const auto store{[&](const uint256& invite_id, int64_t created) {
        OMeasurement::MeasurementInvite invite;
        invite.invite_id = invite_id;
        invite.invited_user = m_user;
        invite.type = OMeasurement::MeasurementType::EXCHANGE_RATE;
        invite.currency_code = "USD";
        invite.created_at = created;
        invite.expires_at = created + 72 * HOUR;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(invite_id, invite));
    }};
    const int64_t t0{TipTime()};
    const CTransaction tx{Carry(CScript() << OP_RETURN)};
    store(uint256{61}, t0);
    store(uint256{62}, t0);
    const auto in_time{rate(uint256{61}, t0 + 10)};
    BOOST_CHECK(OConsensus::ProcessExchangeRateMeasurement(in_time, tx, 102, /*block_time=*/t0 + 24 * HOUR));
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(uint256{61})->is_used);
    auto again{rate(uint256{61}, t0 + 20)};
    BOOST_CHECK(!OConsensus::ProcessExchangeRateMeasurement(again, tx, 102, /*block_time=*/t0 + 24 * HOUR));
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadExchangeRate(again.GetHash()).has_value());
    const auto late{rate(uint256{62}, t0 + 30)};
    BOOST_CHECK(!OConsensus::ProcessExchangeRateMeasurement(late, tx, 102, /*block_time=*/t0 + 24 * HOUR + 1));
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(uint256{62})->is_used);

    // The check itself, both kinds of answer, on the invitation that has not served.
    const auto kind{OMeasurement::MeasurementType::EXCHANGE_RATE};
    BOOST_CHECK(OConsensus::ValidateMeasurementInvitation(uint256{62}, m_user, kind, "OUSD", "USD", t0 + 24 * HOUR));
    BOOST_CHECK(!OConsensus::ValidateMeasurementInvitation(uint256{62}, m_user, kind, "OUSD", "USD", t0 + 24 * HOUR + 1));
    BOOST_CHECK(OConsensus::ValidateMeasurementInvitation(uint256{62}, m_user, kind, "OUSD", "USD", t0 + 24 * HOUR + 1, /*offline=*/true));
    BOOST_CHECK(OConsensus::ValidateMeasurementInvitation(uint256{62}, m_user, kind, "OUSD", "USD", t0 + 72 * HOUR, /*offline=*/true));
    BOOST_CHECK(!OConsensus::ValidateMeasurementInvitation(uint256{62}, m_user, kind, "OUSD", "USD", t0 + 72 * HOUR + 1, /*offline=*/true));
    // Before the invitation existed (a block dated earlier than the one that carried it): no.
    BOOST_CHECK(!OConsensus::ValidateMeasurementInvitation(uint256{62}, m_user, kind, "OUSD", "USD", t0 - 1));
}

// ---------------------------------------------------------------------------
// The block carries the invitations (decided 13 December 2026: nobody invites,
// the people asked are drawn from the eligible users; the invitations travel
// as extra outputs on the miner's reward transaction).
//
// Before: no block carried an invitation; the node created none.
// ---------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(a_block_invites_the_eligible_users)
{
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto block{NewBlock({}, t0)};
    const auto invitations{CoinbaseInvitations(*block)};
    BOOST_REQUIRE_MESSAGE(invitations.size() == 2,
                          "the block carries " << invitations.size() << " invitations for its one eligible user, not one for each kind of measurement");
    BOOST_CHECK_EQUAL(invitations[0].measurement_type, 0x02); // a water price
    BOOST_CHECK_EQUAL(invitations[1].measurement_type, 0x03); // an exchange rate
    BOOST_REQUIRE(Submit(block));
    for (const auto& invitation : invitations) {
        BOOST_CHECK(invitation.invited_user.GetPubKey() == m_user);
        BOOST_CHECK_EQUAL(invitation.currency_code, "USD");
        // Stored, dated by the block that carries it, with 72 hours at most to answer.
        const auto record{OMeasurement::g_measurement_db->ReadInvite(invitation.invite_id)};
        BOOST_REQUIRE(record.has_value());
        BOOST_CHECK(record->invited_user == m_user);
        BOOST_CHECK_EQUAL(record->created_at, t0);
        BOOST_CHECK_EQUAL(record->expires_at, t0 + 72 * HOUR);
        BOOST_CHECK_EQUAL(record->block_height, Height());
        BOOST_CHECK(!record->is_used);
    }
    const auto with_invitations{StateHashes()};

    // The block leaves the chain: its invitations leave with it. It comes back: the same state.
    DisconnectTip();
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invitations[0].invite_id).has_value());
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invitations[1].invite_id).has_value());
    ReconnectTip();
    BOOST_CHECK(StateHashes() == with_invitations);

    // The invited user answers: the measurement is stored and the invitation has served.
    SpendChain chain{m_spendable, m_spendable_value};
    const auto water{Water(invitations[0].invite_id, m_user, t0 + 100)};
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(water.ToScript())}, t0 + 600)));
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadWaterPrice(water.GetHash()).has_value());
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(invitations[0].invite_id)->is_used);
}

// A block whose reward transaction carries other invitations than those every
// node computes is refused: none, fewer, more, another order, another person.
BOOST_AUTO_TEST_CASE(a_block_must_carry_exactly_its_invitations)
{
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto is_invitation{[](const CTxOut& output) {
        OTransactions::CMeasurementInviteData data;
        return OTransactions::CMeasurementInviteData::FromScript(output.scriptPubKey, data);
    }};
    // The block the node builds, its reward transaction changed, mined again.
    const auto changed{[&](const std::function<void(std::vector<CTxOut>&, size_t)>& change) {
        auto block{NewBlock({}, t0)};
        CMutableTransaction coinbase{*block->vtx[0]};
        const size_t first{static_cast<size_t>(std::find_if(coinbase.vout.begin(), coinbase.vout.end(), is_invitation) - coinbase.vout.begin())};
        change(coinbase.vout, first);
        block->vtx[0] = MakeTransactionRef(coinbase);
        node::RegenerateCommitments(*block, *m_node.chainman);
        while (!CheckProofOfWork(block->GetHash(), block->nBits, Params().GetConsensus())) ++block->nNonce;
        return block;
    }};
    BOOST_REQUIRE_MESSAGE(CoinbaseInvitations(*NewBlock({}, t0)).size() == 2, "the block the node builds carries no invitation");

    BOOST_CHECK_MESSAGE(!Submit(changed([&](std::vector<CTxOut>& vout, size_t) {
        vout.erase(std::remove_if(vout.begin(), vout.end(), is_invitation), vout.end());
    })), "a block without its invitations was accepted");
    BOOST_CHECK_MESSAGE(!Submit(changed([](std::vector<CTxOut>& vout, size_t first) {
        vout.erase(vout.begin() + first);
    })), "a block with one invitation missing was accepted");
    BOOST_CHECK_MESSAGE(!Submit(changed([](std::vector<CTxOut>& vout, size_t first) {
        vout.insert(vout.begin() + first, vout[first]);
    })), "a block with an invitation twice was accepted");
    BOOST_CHECK_MESSAGE(!Submit(changed([](std::vector<CTxOut>& vout, size_t first) {
        std::swap(vout[first], vout[first + 1]);
    })), "a block with its invitations in another order was accepted");
    // The miner invites a friend the draw did not pick.
    const CPubKey friend_of_the_miner{AddUser("provider:friend", /*expires=*/1)}; // verified once, long run out: not eligible
    BOOST_CHECK_MESSAGE(!Submit(changed([&](std::vector<CTxOut>& vout, size_t first) {
        OTransactions::CMeasurementInviteData data;
        BOOST_REQUIRE(OTransactions::CMeasurementInviteData::FromScript(vout[first].scriptPubKey, data));
        data.invited_user = friend_of_the_miner;
        vout[first].scriptPubKey = data.ToScript();
    })), "a block inviting somebody the draw did not pick was accepted");

    // Untouched (mined again all the same): accepted.
    BOOST_CHECK(Submit(changed([](std::vector<CTxOut>&, size_t) {})));
}

// A reward transaction is read for its invitations only: a measurement a miner
// puts in its own reward transaction is not counted.
BOOST_AUTO_TEST_CASE(a_measurement_in_a_reward_transaction_is_not_counted)
{
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const uint256 invite_id{uint256{71}};
    StoreInvite(invite_id, m_user, /*expires=*/t0 + DAY);
    const auto water{Water(invite_id, m_user, t0 - 50)};

    auto block{NewBlock({}, t0)};
    CMutableTransaction coinbase{*block->vtx[0]};
    coinbase.vout.insert(coinbase.vout.begin() + 1, CTxOut{0, water.ToScript()}); // before the invitations
    block->vtx[0] = MakeTransactionRef(coinbase);
    node::RegenerateCommitments(*block, *m_node.chainman);
    while (!CheckProofOfWork(block->GetHash(), block->nBits, Params().GetConsensus())) ++block->nNonce;
    BOOST_REQUIRE(Submit(block));
    BOOST_CHECK_MESSAGE(!OMeasurement::g_measurement_db->ReadWaterPrice(water.GetHash()).has_value(),
                        "a measurement in a reward transaction was counted");
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invite_id)->is_used);
    // The block's invitations were read all the same.
    BOOST_REQUIRE_EQUAL(CoinbaseInvitations(*block).size(), 2U);
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(CoinbaseInvitations(*block)[0].invite_id).has_value());

    // The same measurement in an ordinary transaction is counted.
    SpendChain chain{m_spendable, m_spendable_value};
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(water.ToScript())}, t0 + 600)));
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadWaterPrice(water.GetHash()).has_value());
}

// ---------------------------------------------------------------------------
// The signature of a measurement and of a validation is checked.
//
// Before: it was carried and never checked. Every invitation travels in the
// open in its block, with the key of the invited user, so anybody could send
// a measurement in the name of anybody who was invited (independent review of
// 13 December 2026).
// ---------------------------------------------------------------------------

BOOST_AUTO_TEST_CASE(a_measurement_must_be_signed_by_the_invited_user)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    const auto invitations{CoinbaseInvitations(*inviting)}; // for the user: a water price, then an exchange rate
    BOOST_REQUIRE_EQUAL(invitations.size(), 2U);
    BOOST_REQUIRE(Submit(inviting));
    const uint256 water_invite{invitations[0].invite_id}, rate_invite{invitations[1].invite_id};
    const CKey stranger{GenerateRandomKey()};
    const auto rate_of{[&](int64_t when) {
        OTransactions::CExchangeRateMeasurementData data;
        data.from_currency = "OUSD";
        data.to_currency = "USD";
        data.exchange_rate = 1'000'000;
        data.measurer = m_user;
        data.timestamp = when;
        data.invite_id = rate_invite;
        data.proof_data = "https://example.org/ousd-usd";
        Sign(data);
        return data;
    }};

    // In the name of the invited user, signed by somebody else: a water price and an exchange rate.
    auto forged{Water(water_invite, m_user, t0 + 100)};
    forged.price = 9'000'000;
    BOOST_REQUIRE(OTransactions::SignOMessageHash(stranger, forged.GetHash(), forged.signature));
    auto forged_rate{rate_of(t0 + 100)};
    forged_rate.exchange_rate = 9'000'000;
    BOOST_REQUIRE(OTransactions::SignOMessageHash(stranger, forged_rate.GetHash(), forged_rate.signature));
    // Signed by the invited user, then changed: the signature is the one of another price.
    auto changed{Water(water_invite, m_user, t0 + 101)};
    changed.price = 8'000'000;
    // Not signed: one byte where the signature goes.
    auto not_signed{Water(water_invite, m_user, t0 + 102)};
    not_signed.signature = {0x01};
    // An exchange rate signed by the invited user, then changed.
    auto changed_rate{rate_of(t0 + 103)};
    changed_rate.exchange_rate = 7'000'000;
    BOOST_REQUIRE(changed_rate.IsValid());
    for (const auto& data : {forged, changed, not_signed}) BOOST_REQUIRE(data.IsValid());

    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(forged.ToScript()), chain.Carry(changed.ToScript()), chain.Carry(not_signed.ToScript()),
                                   chain.Carry(forged_rate.ToScript()), chain.Carry(changed_rate.ToScript())}, t0 + 600)));
    const auto& db{*OMeasurement::g_measurement_db};
    BOOST_CHECK_MESSAGE(!db.ReadWaterPrice(forged.GetHash()).has_value(), "a water price signed by somebody else than the invited user was stored");
    BOOST_CHECK_MESSAGE(!db.ReadWaterPrice(changed.GetHash()).has_value(), "a water price changed after it was signed was stored");
    BOOST_CHECK_MESSAGE(!db.ReadWaterPrice(not_signed.GetHash()).has_value(), "a water price that is not signed was stored");
    BOOST_CHECK_MESSAGE(!db.ReadExchangeRate(forged_rate.GetHash()).has_value(), "an exchange rate signed by somebody else than the invited user was stored");
    BOOST_CHECK_MESSAGE(!db.ReadExchangeRate(changed_rate.GetHash()).has_value(), "an exchange rate changed after it was signed was stored");
    BOOST_CHECK_MESSAGE(!db.ReadInvite(water_invite)->is_used, "the water price invitation was used by a measurement that is not the invited user's");
    BOOST_CHECK_MESSAGE(!db.ReadInvite(rate_invite)->is_used, "the exchange rate invitation was used by a measurement that is not the invited user's");

    // The invited user's own measurements, with the same invitations: stored.
    const auto water{Water(water_invite, m_user, t0 + 700)};
    const auto rate{rate_of(t0 + 700)};
    SetMockTime(t0 + 1200);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(water.ToScript()), chain.Carry(rate.ToScript())}, t0 + 1200)));
    BOOST_CHECK(db.ReadWaterPrice(water.GetHash()).has_value());
    BOOST_CHECK(db.ReadExchangeRate(rate.GetHash()).has_value());
    BOOST_CHECK(db.ReadInvite(water_invite)->is_used);
    BOOST_CHECK(db.ReadInvite(rate_invite)->is_used);
}

BOOST_AUTO_TEST_CASE(a_validation_must_be_signed_by_its_validator)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    BOOST_REQUIRE(!CoinbaseInvitations(*inviting).empty());
    const uint256 water_invite{CoinbaseInvitations(*inviting)[0].invite_id};
    BOOST_REQUIRE(Submit(inviting));
    const auto water{Water(water_invite, m_user, t0 + 100)};
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(water.ToScript())}, t0 + 600)));
    const auto& db{*OMeasurement::g_measurement_db};
    BOOST_REQUIRE(db.ReadWaterPrice(water.GetHash()).has_value());
    BOOST_REQUIRE(db.ReadWaterPrice(water.GetHash())->validators.empty());

    const CPubKey validator{AddUser("provider:validator", /*expires=*/4000000000)};
    OTransactions::CMeasurementValidationData validation;
    validation.measurement_id = water.GetHash();
    validation.measurement_type = OTransactions::OTxType::WATER_PRICE;
    validation.validator = validator;
    validation.validation_result = true;
    validation.timestamp = t0 + 700;
    validation.validation_notes = "source page checked";

    // In the name of a verified user, signed by somebody else.
    auto forged{validation};
    BOOST_REQUIRE(OTransactions::SignOMessageHash(GenerateRandomKey(), forged.GetHash(), forged.signature));
    BOOST_REQUIRE(forged.IsValid());
    SetMockTime(t0 + 1200);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(forged.ToScript())}, t0 + 1200)));
    BOOST_CHECK_MESSAGE(db.ReadWaterPrice(water.GetHash())->validators.empty(), "a validation signed by somebody else than its validator was counted");
    // Signed by the validator, then turned from "no" to "yes".
    auto turned{validation};
    turned.validation_result = false;
    BOOST_REQUIRE(OTransactions::SignOMessageHash(m_keys.at(validator), turned.GetHash(), turned.signature));
    turned.validation_result = true;
    SetMockTime(t0 + 1800);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(turned.ToScript())}, t0 + 1800)));
    BOOST_CHECK_MESSAGE(db.ReadWaterPrice(water.GetHash())->validators.empty(), "a validation changed after it was signed was counted");

    // The validator's own.
    BOOST_REQUIRE(OTransactions::SignOMessageHash(m_keys.at(validator), validation.GetHash(), validation.signature));
    SetMockTime(t0 + 2400);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(validation.ToScript())}, t0 + 2400)));
    const auto validators{db.ReadWaterPrice(water.GetHash())->validators};
    BOOST_REQUIRE_EQUAL(validators.size(), 1U);
    BOOST_CHECK(validators[0] == validator);
}

// ---------------------------------------------------------------------------
// In a block: an exchange rate above the ceiling and a measurement with an
// oversized proof are not stored and do not use their invitation. Both were,
// before (independent review of 13 December 2026).
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(a_rate_above_the_ceiling_and_an_oversized_proof_are_not_stored)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    const auto invitations{CoinbaseInvitations(*inviting)}; // for the user: a water price, then an exchange rate
    BOOST_REQUIRE_EQUAL(invitations.size(), 2U);
    BOOST_REQUIRE(Submit(inviting));
    const uint256 water_invite{invitations[0].invite_id}, rate_invite{invitations[1].invite_id};
    const int64_t ceiling{1'000'000'000'000'000}; // one billion fiat units for one O, in millionths
    const auto rate_of{[&](int64_t when, int64_t value) {
        OTransactions::CExchangeRateMeasurementData data;
        data.from_currency = "OUSD";
        data.to_currency = "USD";
        data.exchange_rate = value;
        data.measurer = m_user;
        data.timestamp = when;
        data.invite_id = rate_invite;
        data.proof_data = "https://example.org/ousd-usd";
        Sign(data);
        return data;
    }};
    const auto offline{[&](int64_t when, size_t proof_bytes) {
        auto data{Water(water_invite, m_user, when)};
        data.proof_type = "gps_photo";
        data.proof_data = "48.8566,2.3522," + std::string(proof_bytes - 15, 'a');
        Sign(data);
        return data;
    }};
    const auto& db{*OMeasurement::g_measurement_db};

    // Signed by the invited user, with a valid invitation: only the rate and the size are wrong.
    const auto too_high{rate_of(t0 + 100, ceiling + 1)};
    const auto too_long{offline(t0 + 100, 100'000)};
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(too_high.ToScript()), chain.Carry(too_long.ToScript())}, t0 + 600)));
    BOOST_CHECK_MESSAGE(!db.ReadExchangeRate(too_high.GetHash()).has_value(), "an exchange rate above one billion fiat units for one O was stored");
    BOOST_CHECK_MESSAGE(!db.ReadWaterPrice(too_long.GetHash()).has_value(), "a water price with a proof of 100,000 bytes was stored");
    BOOST_CHECK_MESSAGE(!db.ReadInvite(rate_invite)->is_used, "the exchange rate invitation was used by a rate above the ceiling");
    BOOST_CHECK_MESSAGE(!db.ReadInvite(water_invite)->is_used, "the water price invitation was used by a measurement with an oversized proof");

    // At the limits: stored.
    const auto at_ceiling{rate_of(t0 + 700, ceiling)};
    const auto at_size{offline(t0 + 700, 500)};
    SetMockTime(t0 + 1200);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(at_ceiling.ToScript()), chain.Carry(at_size.ToScript())}, t0 + 1200)));
    BOOST_CHECK(db.ReadExchangeRate(at_ceiling.GetHash()).has_value());
    BOOST_CHECK(db.ReadWaterPrice(at_size.GetHash()).has_value());
}

// ---------------------------------------------------------------------------
// The journal of a block is stored once, before its records are written.
//
// Before: the whole journal was written again, and the disk made to confirm
// it, before every record: 1,000 times for a block with 1,000 invitations
// (independent review of 13 December 2026).
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(the_journal_of_a_block_is_stored_once)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    // The validator the block will draw for the two measurements: the only other eligible user.
    const CPubKey validator{AddUser("journal_test_validator", 4000000000)};
    const auto before{StateHashes()};
    const auto stores_of{[&](const std::shared_ptr<CBlock>& block) {
        const int stores{OConsensus::OJournalStoresForTesting()};
        BOOST_REQUIRE(Submit(block));
        return OConsensus::OJournalStoresForTesting() - stores;
    }};
    const auto& db{*OMeasurement::g_measurement_db};

    // A block with two invitations: the journal is stored when it opens (empty), and once with both.
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    const auto invitations{CoinbaseInvitations(*inviting)}; // for each of the two users: a water price and an exchange rate
    BOOST_REQUIRE_EQUAL(invitations.size(), 4U);
    int stores{stores_of(inviting)};
    BOOST_CHECK_MESSAGE(stores == 2, "the journal of a block with two invitations was stored " << stores << " times, not 2");
    uint256 water_invite, rate_invite;
    for (const auto& invitation : invitations) {
        if (invitation.invited_user.GetPubKey() != m_user) continue;
        (invitation.measurement_type == 0x02 ? water_invite : rate_invite) = invitation.invite_id;
    }
    BOOST_REQUIRE(!water_invite.IsNull() && !rate_invite.IsNull());
    const auto invited{StateHashes()};

    // A block with a water price and an exchange rate: four records change (two measurements, two invitations).
    const auto water{Water(water_invite, m_user, t0 + 100)};
    OTransactions::CExchangeRateMeasurementData rate;
    rate.from_currency = "OUSD";
    rate.to_currency = "USD";
    rate.exchange_rate = 1'000'000;
    rate.measurer = m_user;
    rate.timestamp = t0 + 100;
    rate.invite_id = rate_invite;
    rate.proof_data = "https://example.org/ousd-usd";
    Sign(rate);
    SetMockTime(t0 + 600);
    stores = stores_of(NewBlock({chain.Carry(water.ToScript()), chain.Carry(rate.ToScript())}, t0 + 600));
    BOOST_CHECK_MESSAGE(stores == 2, "the journal of a block with two measurements was stored " << stores << " times, not 2");
    BOOST_REQUIRE(db.ReadWaterPrice(water.GetHash()).has_value());
    BOOST_REQUIRE(db.ReadExchangeRate(rate.GetHash()).has_value());
    BOOST_REQUIRE(db.ReadInvite(water_invite)->is_used);
    const auto measured{StateHashes()};

    // A block with a validation of each measurement, and with a water price nobody may send (not
    // signed by the invited user): each validation changes one record, the other message changes nothing.
    // The same block invites the validator for both measurements, and the validator answers in it.
    OTransactions::CMeasurementValidationData validation;
    validation.measurement_id = water.GetHash();
    validation.measurement_type = OTransactions::OTxType::WATER_PRICE;
    validation.validator = validator;
    validation.validation_result = true;
    validation.timestamp = t0 + 700;
    validation.validation_notes = "source page checked";
    BOOST_REQUIRE(OTransactions::SignOMessageHash(m_keys.at(validator), validation.GetHash(), validation.signature));
    auto rate_validation{validation};
    rate_validation.measurement_id = rate.GetHash();
    rate_validation.measurement_type = OTransactions::OTxType::EXCHANGE_RATE;
    BOOST_REQUIRE(OTransactions::SignOMessageHash(m_keys.at(validator), rate_validation.GetHash(), rate_validation.signature));
    auto forged{Water(rate_invite, m_user, t0 + 700)};
    BOOST_REQUIRE(OTransactions::SignOMessageHash(GenerateRandomKey(), forged.GetHash(), forged.signature));
    SetMockTime(t0 + 1200);
    stores = stores_of(NewBlock({chain.Carry(validation.ToScript()), chain.Carry(rate_validation.ToScript()), chain.Carry(forged.ToScript())}, t0 + 1200));
    BOOST_CHECK_MESSAGE(stores == 2, "the journal of a block with two validations was stored " << stores << " times, not 2");
    BOOST_REQUIRE_EQUAL(db.ReadWaterPrice(water.GetHash())->validators.size(), 1U);
    BOOST_REQUIRE_EQUAL(db.ReadExchangeRate(rate.GetHash())->validators.size(), 1U);
    BOOST_REQUIRE(!db.ReadWaterPrice(forged.GetHash()).has_value());

    // Each block removed puts back exactly what it changed, whatever the journal noted.
    DisconnectTip();
    BOOST_CHECK_MESSAGE(StateHashes() == measured, "removing the block of the validation did not give back the state before it");
    BOOST_CHECK(db.ReadWaterPrice(water.GetHash())->validators.empty());
    BOOST_CHECK(db.ReadExchangeRate(rate.GetHash())->validators.empty());
    DisconnectTip();
    BOOST_CHECK_MESSAGE(StateHashes() == invited, "removing the block of the measurements did not give back the state before it");
    BOOST_CHECK(!db.ReadInvite(water_invite)->is_used);
    DisconnectTip();
    BOOST_CHECK_MESSAGE(StateHashes() == before, "removing the block of the invitations did not give back the state before it");
}

// ---------------------------------------------------------------------------
// A journal that is there and cannot be read is not taken as absent.
//
// Before: a journal that could not be read back (above 32 MiB the database
// refuses to give it) counted as "this block has no journal": the block was
// taken as never applied, and removing it answered "done" without putting
// anything back. Opening a journal that could not be decoded emptied it, and
// the next record written replaced it (independent review of 13 December 2026).
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(a_journal_that_cannot_be_read_is_not_taken_as_absent)
{
    auto& identity{*OConsensus::g_brightid_db};

    // Stored, and not a journal: it cannot be decoded.
    const uint256 damaged{uint256{77}};
    const std::vector<unsigned char> garbage{0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    BOOST_REQUIRE(identity.WriteBlockJournal(damaged, garbage));
    bool refused{false};
    try {
        OConsensus::OJournalBegin(damaged);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    OConsensus::OJournalEnd();
    BOOST_CHECK_MESSAGE(refused, "a journal that cannot be decoded was opened as an empty one");
    BOOST_CHECK(identity.ReadBlockJournal(damaged) == garbage); // left as it was
    BOOST_CHECK(!OConsensus::UndoOBlockState(damaged));
    BOOST_REQUIRE(identity.EraseBlockJournal(damaged));

    // Stored, and too large for the database to give back.
    const uint256 oversized{uint256{78}};
    BOOST_REQUIRE(identity.WriteBlockJournal(oversized, std::vector<unsigned char>(size_t{0x02000000} + 1, 0x00)));
    BOOST_REQUIRE(!identity.ReadBlockJournal(oversized).has_value());
    BOOST_CHECK_MESSAGE(OConsensus::OBlockStateApplied(oversized), "a block whose journal cannot be read is taken as never applied");
    BOOST_CHECK_MESSAGE(!OConsensus::UndoOBlockState(oversized), "removing a block whose journal cannot be read answered that all was put back");
    BOOST_REQUIRE(identity.EraseBlockJournal(oversized));
    BOOST_CHECK(!OConsensus::OBlockStateApplied(oversized));
}

// A block the node applies a second time (it is connected again after an
// unclean stop) finds its journal and adds nothing to it: the values noted the
// first time are the ones to put back.
BOOST_AUTO_TEST_CASE(a_block_applied_a_second_time_adds_nothing_to_its_journal)
{
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto block{NewBlock({}, t0)};
    BOOST_REQUIRE_EQUAL(CoinbaseInvitations(*block).size(), 2U);
    BOOST_REQUIRE(Submit(block));
    const auto journal{OConsensus::g_brightid_db->ReadBlockJournal(block->GetHash())};
    BOOST_REQUIRE(journal.has_value());
    const int stores{OConsensus::OJournalStoresForTesting()};

    OConsensus::OJournalBegin(block->GetHash());
    OConsensus::OJournalNoteAhead();
    OConsensus::NoteOBlockRecords(*block);
    OConsensus::OJournalStoreNoted();
    OConsensus::OJournalEnd();
    BOOST_CHECK_MESSAGE(OConsensus::OJournalStoresForTesting() == stores, "the journal of a block applied a second time was stored again");
    BOOST_CHECK_MESSAGE(OConsensus::g_brightid_db->ReadBlockJournal(block->GetHash()) == journal,
                        "the journal of a block changed when the block was applied a second time");
}

// ---------------------------------------------------------------------------
// An exchange rate invitation for a currency covers one pair: the O currency
// into its fiat currency ("OUSD" into "USD"), in that order.
//
// Before: it was enough that either side of the pair was the currency of the
// invitation or its O currency. An invitation for the dollar let its holder
// send the euro's O currency into the dollar, or the pair the other way
// round. Such a rate was stored and used the invitation, and no average ever
// read it: the averages and the count of the day read "OUSD" into "USD" only
// (independent review of 13 December 2026).
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(an_exchange_rate_invitation_covers_its_own_pair_only)
{
    const auto kind{OMeasurement::MeasurementType::EXCHANGE_RATE};

    // The check itself, on a stored invitation for the dollar.
    const int64_t expires{TipTime() + DAY};
    OMeasurement::MeasurementInvite stored;
    stored.invite_id = uint256{71};
    stored.invited_user = m_user;
    stored.type = kind;
    stored.currency_code = "USD";
    stored.created_at = expires - DAY;
    stored.expires_at = expires;
    BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(stored.invite_id, stored));
    const auto covers{[&](const std::string& from, const std::string& to) {
        return OConsensus::ValidateMeasurementInvitation(stored.invite_id, m_user, kind, from, to, /*block_time=*/expires);
    }};
    BOOST_CHECK(covers("OUSD", "USD"));
    BOOST_CHECK_MESSAGE(!covers("USD", "OUSD"), "the pair the other way round is covered");
    BOOST_CHECK_MESSAGE(!covers("OEUR", "USD"), "another O currency into the dollar is covered");
    BOOST_CHECK_MESSAGE(!covers("OUSD", "EUR"), "the dollar's O currency into another currency is covered");
    BOOST_CHECK_MESSAGE(!covers("USD", "USD"), "the dollar into itself is covered");
    BOOST_CHECK_MESSAGE(!covers("OUSD", "OUSD"), "the O currency into itself is covered");
    BOOST_CHECK_MESSAGE(!covers("OUSD", ""), "a pair without its second currency is covered");
    BOOST_CHECK_MESSAGE(!covers("USD", "EUR"), "the dollar into another currency is covered");
    BOOST_CHECK(!covers("OEUR", "EUR")); // was refused already
    // A water price invitation is not changed: the currency measured.
    StoreInvite(uint256{72}, m_user, expires);
    BOOST_CHECK(OConsensus::ValidateMeasurementInvitation(uint256{72}, m_user, OMeasurement::MeasurementType::WATER_PRICE, "USD", "", expires));
    BOOST_CHECK(!OConsensus::ValidateMeasurementInvitation(uint256{72}, m_user, OMeasurement::MeasurementType::WATER_PRICE, "EUR", "", expires));

    // In a block, with the invitation the block drew: another pair is not stored and does not use it.
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    const auto invitations{CoinbaseInvitations(*inviting)}; // for the user: a water price, then an exchange rate
    BOOST_REQUIRE_EQUAL(invitations.size(), 2U);
    BOOST_REQUIRE(Submit(inviting));
    const uint256 rate_invite{invitations[1].invite_id};
    const auto rate_of{[&](const std::string& from, const std::string& to, int64_t when) {
        OTransactions::CExchangeRateMeasurementData data;
        data.from_currency = from;
        data.to_currency = to;
        data.exchange_rate = 1'000'000;
        data.measurer = m_user;
        data.timestamp = when;
        data.invite_id = rate_invite;
        data.proof_data = "https://example.org/rate";
        Sign(data);
        BOOST_REQUIRE(data.IsValid());
        return data;
    }};
    const auto& db{*OMeasurement::g_measurement_db};
    const auto euro_into_dollar{rate_of("OEUR", "USD", t0 + 100)};
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(euro_into_dollar.ToScript())}, t0 + 600)));
    BOOST_CHECK_MESSAGE(!db.ReadExchangeRate(euro_into_dollar.GetHash()).has_value(), "a rate of another pair was stored under an invitation for the dollar");
    BOOST_CHECK_MESSAGE(!db.ReadInvite(rate_invite)->is_used, "the invitation for the dollar was used by a rate of another pair");
    const auto reversed{rate_of("USD", "OUSD", t0 + 700)};
    SetMockTime(t0 + 1200);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(reversed.ToScript())}, t0 + 1200)));
    BOOST_CHECK_MESSAGE(!db.ReadExchangeRate(reversed.GetHash()).has_value(), "a rate the other way round was stored");
    BOOST_CHECK_MESSAGE(!db.ReadInvite(rate_invite)->is_used, "the invitation was used by a rate the other way round");

    // Its own pair: stored, and it is the one the averages read.
    const auto own{rate_of("OUSD", "USD", t0 + 1300)};
    SetMockTime(t0 + 1800);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(own.ToScript())}, t0 + 1800)));
    BOOST_CHECK(db.ReadExchangeRate(own.GetHash()).has_value());
    BOOST_CHECK(db.ReadInvite(rate_invite)->is_used);
    BOOST_CHECK_EQUAL(db.GetExchangeRatesInRange("OUSD", "USD", t0, t0 + 1800).size(), 1U);
}

// Blocks built, tested and added by the node: the table of users is read once
// for all of them, as long as no block changes a user. (It was read for every
// block, and several times: when the block is built, tested and added.)
BOOST_AUTO_TEST_CASE(the_blocks_of_a_chain_read_the_users_once)
{
    const int64_t t0{TipTime() + 600};
    const uint64_t start{OConsensus::g_brightid_db->UserTableScansForTesting()};
    SetMockTime(t0);
    const auto first{NewBlock({}, t0)};
    BOOST_REQUIRE_EQUAL(CoinbaseInvitations(*first).size(), 2U);
    BOOST_REQUIRE(Submit(first));
    SetMockTime(t0 + 600);
    const auto second{NewBlock({}, t0 + 600)};
    BOOST_REQUIRE_EQUAL(CoinbaseInvitations(*second).size(), 2U);
    BOOST_REQUIRE(Submit(second));
    const uint64_t read{OConsensus::g_brightid_db->UserTableScansForTesting() - start};
    BOOST_CHECK_MESSAGE(read <= 1, "the table of users was read " << read << " times for two blocks, not once");
}

// ---------------------------------------------------------------------------
// A measurement is dated by the block that stores it.
//
// Before: the record kept the date its sender wrote, checked only to be above
// zero. That date decides whether the measurement counts in the 24 hours that
// size the invitations and in the 7 days of the stability check: a sender
// could place a measurement inside or outside any of them (independent review
// of 13 December 2026; decided the same day: the time of the block).
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(a_measurement_is_dated_by_the_block_that_stores_it)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    const auto invitations{CoinbaseInvitations(*inviting)}; // for the user: a water price, then an exchange rate
    BOOST_REQUIRE_EQUAL(invitations.size(), 2U);
    BOOST_REQUIRE(Submit(inviting));
    const auto before{StateHashes()};

    // A water price its sender dates thirty days back, and an exchange rate dated thirty days ahead.
    const int64_t stored_at{t0 + 600};
    const auto water{Water(invitations[0].invite_id, m_user, stored_at - 30 * DAY)};
    OTransactions::CExchangeRateMeasurementData rate;
    rate.from_currency = "OUSD";
    rate.to_currency = "USD";
    rate.exchange_rate = 1'000'000;
    rate.measurer = m_user;
    rate.timestamp = stored_at + 30 * DAY;
    rate.invite_id = invitations[1].invite_id;
    rate.proof_data = "https://example.org/ousd-usd";
    Sign(rate);
    SetMockTime(stored_at);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(water.ToScript()), chain.Carry(rate.ToScript())}, stored_at)));
    const auto& db{*OMeasurement::g_measurement_db};
    const auto water_record{db.ReadWaterPrice(water.GetHash())};
    const auto rate_record{db.ReadExchangeRate(rate.GetHash())};
    BOOST_REQUIRE(water_record.has_value());
    BOOST_REQUIRE(rate_record.has_value());
    BOOST_CHECK_MESSAGE(water_record->timestamp == stored_at, "the water price is dated " << water_record->timestamp - stored_at << " seconds from the time of its block");
    BOOST_CHECK_MESSAGE(rate_record->timestamp == stored_at, "the exchange rate is dated " << rate_record->timestamp - stored_at << " seconds from the time of its block");

    // Both count in the day that ends at their block, and in no other day.
    BOOST_CHECK_MESSAGE(db.GetWaterPricesInRange("USD", stored_at - DAY, stored_at).size() == 1U, "the water price does not count in the day that ends at its block");
    BOOST_CHECK_MESSAGE(db.GetExchangeRatesInRange("OUSD", "USD", stored_at - DAY, stored_at).size() == 1U, "the exchange rate does not count in the day that ends at its block");
    BOOST_CHECK_MESSAGE(db.GetWaterPricesInRange("USD", stored_at - 31 * DAY, stored_at - 29 * DAY).empty(), "the water price counts in the days its sender chose");
    BOOST_CHECK_MESSAGE(db.GetExchangeRatesInRange("OUSD", "USD", stored_at + 29 * DAY, stored_at + 31 * DAY).empty(), "the exchange rate counts in the days its sender chose");

    // Removing the block removes both, whatever their date.
    DisconnectTip();
    BOOST_CHECK(StateHashes() == before);
    BOOST_CHECK(db.GetWaterPricesInRange("USD", stored_at - 31 * DAY, stored_at + 31 * DAY).empty());
    BOOST_CHECK(db.GetExchangeRatesInRange("OUSD", "USD", stored_at - 31 * DAY, stored_at + 31 * DAY).empty());
}

// ---------------------------------------------------------------------------
// What the node reports follows the chain, not only its clock.
//
// A block may be dated ahead of a node's clock (up to two hours), and a
// measurement is dated by its block. The commands that report averages and
// recent measurements ended their window at the node's clock: a measurement
// the node had stored was missing from what it reported until its clock
// caught up (decided on 14 December 2026: the later of the clock and the time
// of the last block applied).
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(what_the_node_reports_follows_the_chain_not_only_its_clock)
{
    SpendChain chain{m_spendable, m_spendable_value};
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0); // the clock of this node stays here
    const auto inviting{NewBlock({}, t0)};
    const auto invitations{CoinbaseInvitations(*inviting)}; // for the user: a water price, then an exchange rate
    BOOST_REQUIRE_EQUAL(invitations.size(), 2U);
    BOOST_REQUIRE(Submit(inviting));

    // Two blocks dated one hour ahead of the clock, each with a water price; the first with an exchange rate too.
    const int64_t first_at{t0 + HOUR}, second_at{t0 + HOUR + 600};
    const auto water{Water(invitations[0].invite_id, m_user, first_at)};
    OTransactions::CExchangeRateMeasurementData rate;
    rate.from_currency = "OUSD";
    rate.to_currency = "USD";
    rate.exchange_rate = 1'000'000;
    rate.measurer = m_user;
    rate.timestamp = first_at;
    rate.invite_id = invitations[1].invite_id;
    rate.proof_data = "https://example.org/ousd-usd";
    Sign(rate);
    const auto first{NewBlock({chain.Carry(water.ToScript()), chain.Carry(rate.ToScript())}, first_at)};
    const auto more_invitations{CoinbaseInvitations(*first)};
    BOOST_REQUIRE_EQUAL(more_invitations.size(), 2U);
    BOOST_REQUIRE(Submit(first));
    auto dearer{Water(more_invitations[0].invite_id, m_user, second_at)};
    dearer.price = 1'800'000;
    Sign(dearer);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(dearer.ToScript())}, second_at)));
    const auto& db{*OMeasurement::g_measurement_db};
    BOOST_REQUIRE(db.ReadWaterPrice(water.GetHash()).has_value());
    BOOST_REQUIRE(db.ReadWaterPrice(dearer.GetHash()).has_value());
    BOOST_REQUIRE(db.ReadExchangeRate(rate.GetHash()).has_value());
    // This case is about the clock: the three measurements are written as validated here
    // (how a measurement gets its validations is told by the cases at the end of this file).
    for (const uint256& id : {water.GetHash(), dearer.GetHash()}) {
        auto record{*db.ReadWaterPrice(id)};
        record.is_validated = true;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(id, record));
    }
    {
        auto record{*db.ReadExchangeRate(rate.GetHash())};
        record.is_validated = true;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(rate.GetHash(), record));
    }

    const auto& system{OMeasurement::g_measurement_system};
    const auto reported{[&](const std::string& when) {
        const auto water_average{system.GetAverageWaterPriceWithConfidence("USD", 7)};
        BOOST_CHECK_MESSAGE(water_average.has_value() && water_average->measurement_count == 2,
                            "the average water price does not count the two stored water prices " << when);
        const auto rate_average{system.GetAverageExchangeRateWithConfidence("OUSD", "USD", 7)};
        BOOST_CHECK_MESSAGE(rate_average.has_value() && rate_average->measurement_count == 1,
                            "the average exchange rate does not count the stored rate " << when);
        BOOST_CHECK_MESSAGE(db.GetRecentWaterPrices("USD", 7).size() == 2U, "the recent water prices are not the two stored " << when);
        BOOST_CHECK_MESSAGE(db.GetRecentExchangeRates("OUSD", "USD", 7).size() == 1U, "the recent exchange rates are not the one stored " << when);
        // Two different prices: their spread is not zero.
        BOOST_CHECK_MESSAGE(system.CalculateVolatility(OMeasurement::MeasurementType::WATER_PRICE, "USD", 7) > 0.0,
                            "the spread of the water prices is given as zero " << when);
    }};
    reported("while the clock is behind the last block");
    SetMockTime(second_at + HOUR);
    reported("once the clock has passed the last block");
}

// The time the reports are taken at: the later of the clock and the time of
// the last block applied. It follows the chain back when a block is removed.
BOOST_AUTO_TEST_CASE(the_time_of_the_reports_is_the_later_of_the_clock_and_the_last_block)
{
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    BOOST_REQUIRE(Submit(NewBlock({}, t0)));
    BOOST_CHECK_EQUAL(OMeasurement::ReportTime(), t0);
    BOOST_REQUIRE(Submit(NewBlock({}, t0 + HOUR))); // dated ahead of the clock
    BOOST_CHECK_EQUAL(OMeasurement::ReportTime(), t0 + HOUR);
    DisconnectTip();
    BOOST_CHECK_EQUAL(OMeasurement::ReportTime(), t0);
    SetMockTime(t0 + 2 * HOUR); // the clock ahead of the last block
    BOOST_CHECK_EQUAL(OMeasurement::ReportTime(), t0 + 2 * HOUR);
    SetMockTime(t0 - HOUR); // and behind it
    BOOST_CHECK_EQUAL(OMeasurement::ReportTime(), t0);
}

// The invitations already out are subtracted from what a block sends (decided
// 13 December 2026). Nothing is measured: 200 measurements missing, 400
// invitations wanted at one answer for two.
BOOST_AUTO_TEST_CASE(a_block_invites_nobody_when_the_invitations_out_cover_what_is_missing)
{
    // A block four days after the chain of the test: its two invitations are the only ones of the
    // last three days, and too few for the share to be measured.
    const int64_t t{TipTime() + 4 * DAY};
    SetMockTime(t);
    BOOST_REQUIRE(Submit(NewBlock({}, t)));
    const auto out{[&](int n) {
        OMeasurement::MeasurementInvite invite;
        invite.invite_id = (HashWriter{} << std::string{"an invitation out"} << n).GetSHA256();
        invite.invited_user = m_user;
        invite.type = OMeasurement::MeasurementType::WATER_PRICE;
        invite.currency_code = "USD";
        invite.created_at = t - 30 * HOUR; // still answerable, and older than the day over which the share is measured
        invite.expires_at = invite.created_at + 72 * HOUR;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(invite.invite_id, invite));
        return invite.invite_id;
    }};
    const auto water_invitations{[&](const CBlock& block) {
        int count{0};
        for (const auto& invitation : CoinbaseInvitations(block)) count += invitation.measurement_type == 0x02;
        return count;
    }};
    SetMockTime(t + 600);
    // 399 water price invitations are out for the dollar (398 and the one of the block above): one is still wanted.
    uint256 last;
    for (int n = 1; n <= 398; ++n) last = out(n);
    BOOST_CHECK_EQUAL(water_invitations(*NewBlock({}, t + 600)), 1);
    // 400 are out: no water price invitation; the exchange rate has one out of 400 wanted and is still asked.
    out(399);
    const auto block{NewBlock({}, t + 600)};
    BOOST_CHECK_MESSAGE(water_invitations(*block) == 0, "400 invitations wanted and 400 out: the block still carries a water price invitation");
    BOOST_CHECK_EQUAL(CoinbaseInvitations(*block).size(), 1U);
    // One of them serves: one is wanted again.
    BOOST_REQUIRE(OMeasurement::g_measurement_db->MarkInviteUsed(last));
    BOOST_CHECK_EQUAL(water_invitations(*NewBlock({}, t + 600)), 1);
    // Every node agrees: the block built with 400 out is refused now that 399 are, the one built now is accepted.
    BOOST_CHECK_MESSAGE(!Submit(block), "a block without the invitation that is wanted was accepted");
    BOOST_CHECK(Submit(NewBlock({}, t + 600)));
}

// Validators through the blocks of a chain (issue #19): the block after a
// measurement carries the invitations of its two validators, a node stores
// them as the seats of that measurement, and the next block carries none.
BOOST_AUTO_TEST_CASE(the_block_after_a_measurement_invites_its_two_validators)
{
    const CPubKey second{AddUser("validator_test_user_2", /*expires=*/4000000000)};
    const CPubKey third{AddUser("validator_test_user_3", /*expires=*/4000000000)};
    SpendChain chain{m_spendable, m_spendable_value};
    const auto validations{[&](const CBlock& block) {
        std::vector<OTransactions::CMeasurementInviteData> found;
        for (const auto& i : CoinbaseInvitations(block)) {
            if (OTransactions::IsValidationInviteKind(i.measurement_type)) found.push_back(i);
        }
        return found;
    }};
    const int64_t t0{TipTime() + 600};
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    BOOST_CHECK(validations(*inviting).empty());
    uint256 invite_id;
    for (const auto& i : CoinbaseInvitations(*inviting)) {
        if (i.measurement_type == 0x02 && i.invited_user.GetPubKey() == m_user) invite_id = i.invite_id;
    }
    BOOST_REQUIRE(!invite_id.IsNull());
    BOOST_REQUIRE(Submit(inviting));

    // The user answers with an online measurement.
    const auto water{Water(invite_id, m_user, t0 + 100)};
    SetMockTime(t0 + 600);
    const auto measuring{NewBlock({chain.Carry(water.ToScript())}, t0 + 600)};
    BOOST_CHECK(validations(*measuring).empty());
    BOOST_REQUIRE(Submit(measuring));
    BOOST_REQUIRE(OMeasurement::g_measurement_db->ReadWaterPrice(water.GetHash()).has_value());
    const auto waiting{StateHashes()};

    // The block after: its two validators, first in the reward transaction, never the measurer.
    SetMockTime(t0 + 1200);
    const auto seating{NewBlock({}, t0 + 1200)};
    const auto all{CoinbaseInvitations(*seating)};
    const auto seats{validations(*seating)};
    BOOST_REQUIRE_MESSAGE(seats.size() == 2, seats.size() << " invitations to validate in the block after the measurement, not 2");
    BOOST_CHECK(OTransactions::IsValidationInviteKind(all[0].measurement_type) && OTransactions::IsValidationInviteKind(all[1].measurement_type));
    std::set<CPubKey> drawn;
    for (const auto& seat : seats) {
        BOOST_CHECK_EQUAL(seat.measurement_type, OTransactions::INVITE_KIND_VALIDATE_WATER_ONLINE);
        BOOST_CHECK(seat.measurement_id == water.GetHash());
        drawn.insert(seat.invited_user.GetPubKey());
    }
    BOOST_CHECK((drawn == std::set<CPubKey>{second, third}));
    BOOST_REQUIRE(Submit(seating));
    BOOST_REQUIRE_EQUAL(Height(), 104);

    // Stored as the seats of the measurement: 24 hours from the block that carries them.
    for (const auto& seat : seats) {
        const auto record{OMeasurement::g_measurement_db->ReadInvite(seat.invite_id)};
        BOOST_REQUIRE_MESSAGE(record.has_value(), "an invitation to validate carried by a block is not stored");
        BOOST_CHECK(record->type == OMeasurement::MeasurementType::ONLINE_WATER_PRICE_VALIDATION);
        BOOST_CHECK(record->measurement_id == water.GetHash());
        BOOST_CHECK(record->invited_user == seat.invited_user.GetPubKey());
        BOOST_CHECK_EQUAL(record->created_at, t0 + 1200);
        BOOST_CHECK_EQUAL(record->expires_at, t0 + 1200 + 24 * HOUR);
        BOOST_CHECK(!record->is_used);
    }
    const auto seated{StateHashes()};

    // That block leaves the chain: the seats go with it and the measurement waits again. It comes back: the same state.
    DisconnectTip();
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(seats[0].invite_id).has_value());
    BOOST_CHECK(StateHashes().second == waiting.second);
    BOOST_CHECK_EQUAL(validations(*NewBlock({}, t0 + 1200)).size(), 2U);
    ReconnectTip();
    BOOST_CHECK(StateHashes() == seated);

    // The next block: the measurement holds its seats, nobody else is invited to validate it.
    SetMockTime(t0 + 1800);
    const auto after{NewBlock({}, t0 + 1800)};
    BOOST_CHECK(validations(*after).empty());
    BOOST_REQUIRE(Submit(after));
    BOOST_CHECK_EQUAL(Height(), 105);
}

// On a chain whose minimum pool is 3 (the option of the local network): the
// blocks carry no invitation while the currency has one or two eligible
// users, and carry them from the third. The miner and the check of a block
// read the same minimum, or the chain would refuse its own blocks.
struct OPoolOfThreeSetup : public OBlockTimeSetup {
    OPoolOfThreeSetup() : OBlockTimeSetup{TestOpts{.extra_args = {"-ominmeasurerpool=3"}}} {}
};

BOOST_FIXTURE_TEST_CASE(a_chain_invites_a_currency_from_its_minimum_pool, OPoolOfThreeSetup)
{
    BOOST_REQUIRE_EQUAL(m_node.chainman->GetConsensus().o_min_measurer_pool, 3);
    const auto stored{[] {
        return OMeasurement::g_measurement_db->CountInvitesInRange(OMeasurement::MeasurementType::WATER_PRICE, "USD", 0, std::numeric_limits<int64_t>::max());
    }};
    // The 101 blocks of the chain of the test, with one eligible user: no invitation.
    BOOST_CHECK_EQUAL(stored(), 0U);
    int64_t t{TipTime() + 600};
    const auto next{[&] {
        SetMockTime(t);
        const auto block{NewBlock({}, t)};
        t += 600;
        return block;
    }};

    auto block{next()};
    BOOST_CHECK(CoinbaseInvitations(*block).empty());
    BOOST_REQUIRE(Submit(block));

    AddUser("pool_test_user_2", /*expires=*/4000000000);
    block = next();
    BOOST_CHECK(CoinbaseInvitations(*block).empty());
    BOOST_REQUIRE(Submit(block));
    BOOST_CHECK_EQUAL(stored(), 0U);

    AddUser("pool_test_user_3", /*expires=*/4000000000);
    block = next();
    BOOST_CHECK_EQUAL(CoinbaseInvitations(*block).size(), 6U); // three users, a water price and an exchange rate each
    BOOST_REQUIRE(Submit(block));
    BOOST_CHECK_EQUAL(stored(), 3U);
}

// ---------------------------------------------------------------------------
// The answers of the validators are read (issue #19, decided 15 December 2026)
//
// Two validators drawn by the block check a measurement. Two yes: it counts.
// Two no: it does not. One yes and one no: the block draws a third, and the
// majority decides. Only the holder of an invitation to validate THAT
// measurement is read, once, and in its time.
// Before: a measurement counted the moment it was stored, any verified user
// could validate (the measurer too), and the yes or no was never read.
// ---------------------------------------------------------------------------

namespace {
struct ValidationSetup : OBlockTimeSetup {
    CPubKey m_measurer, m_v1, m_v2, m_v3, m_stranger;
    int64_t t0{0};

    ValidationSetup()
    {
        m_measurer = m_user;
        m_v1 = AddUser("validation_test_validator_1", 4000000000);
        m_v2 = AddUser("validation_test_validator_2", 4000000000);
        m_v3 = AddUser("validation_test_validator_3", 4000000000);
        m_stranger = AddUser("validation_test_not_invited", 4000000000);
        t0 = TipTime() + 600;
    }

    //! A water price as the node stores it for its invited measurer, in a block dated t0.
    uint256 Measured(int n = 1)
    {
        const uint256 invite_id{static_cast<uint8_t>(100 + n)};
        StoreInvite(invite_id, m_measurer, t0 + DAY);
        const auto water{Water(invite_id, m_measurer, t0)};
        BOOST_REQUIRE(OConsensus::ProcessWaterPriceMeasurement(water, CTransaction{Carry(water.ToScript())}, 102, t0));
        return water.GetHash();
    }

    //! A seat as a block stores it: an invitation for `user` to validate `measurement`, good until `expires`.
    uint256 Seat(const uint256& measurement, const CPubKey& user, int n, int64_t expires,
                 OMeasurement::MeasurementType type = OMeasurement::MeasurementType::ONLINE_WATER_PRICE_VALIDATION)
    {
        OMeasurement::MeasurementInvite invite;
        invite.invite_id = uint256{static_cast<uint8_t>(200 + n)};
        invite.invited_user = user;
        invite.type = type;
        invite.measurement_id = measurement;
        invite.currency_code = "USD";
        invite.created_at = expires - DAY;
        invite.expires_at = expires;
        invite.block_height = 102;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(invite.invite_id, invite));
        return invite.invite_id;
    }

    //! The signed answer of `user` about `measurement`, as a block dated `when` hands it to the node.
    bool Answer(const uint256& measurement, const CPubKey& user, bool yes, int64_t when,
                OTransactions::OTxType type = OTransactions::OTxType::WATER_PRICE)
    {
        OTransactions::CMeasurementValidationData data;
        data.measurement_id = measurement;
        data.measurement_type = type;
        data.validator = user;
        data.validation_result = yes;
        data.timestamp = when;
        data.validation_notes = "checked";
        BOOST_REQUIRE(OTransactions::SignOMessageHash(m_keys.at(user), data.GetHash(), data.signature));
        BOOST_REQUIRE(data.IsValid());
        return OConsensus::ProcessMeasurementValidation(data, CTransaction{Carry(data.ToScript())}, 103, when);
    }

    OMeasurement::WaterPriceMeasurement Record(const uint256& measurement) const
    {
        const auto record{OMeasurement::g_measurement_db->ReadWaterPrice(measurement)};
        BOOST_REQUIRE(record.has_value());
        return *record;
    }

    //! The people the next block would invite to validate `measurement`.
    std::vector<CPubKey> Drawn(const uint256& measurement, int64_t previous_block_time) const
    {
        std::vector<CPubKey> users;
        for (const auto& invitation : OMeasurement::BlockInvitations(*OConsensus::g_brightid_db, *OMeasurement::g_measurement_db, uint256{7},
                                                                    previous_block_time, 103, /*min_pool=*/1)) {
            if (invitation.measurement_id == measurement) users.push_back(invitation.invited_user.GetPubKey());
        }
        return users;
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(a_measurement_does_not_count_before_its_validations, ValidationSetup)
{
    const uint256 measured{Measured()};
    BOOST_CHECK_MESSAGE(!Record(measured).is_validated, "a measurement counts the moment it is stored, before anybody validated it");
    BOOST_CHECK(Record(measured).validators.empty());
    // It waits for its two validators: the next block draws them, never the measurer.
    const auto drawn{Drawn(measured, t0)};
    BOOST_REQUIRE_EQUAL(drawn.size(), 2U);
    BOOST_CHECK(drawn[0] != m_measurer && drawn[1] != m_measurer && drawn[0] != drawn[1]);
}

BOOST_FIXTURE_TEST_CASE(two_validators_who_say_yes_make_a_measurement_count, ValidationSetup)
{
    const uint256 measured{Measured()};
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
    BOOST_CHECK_MESSAGE(!Record(measured).is_validated, "a measurement counts with one validation");
    BOOST_CHECK(Answer(measured, m_v2, /*yes=*/true, t0 + 1200));
    BOOST_CHECK_MESSAGE(Record(measured).is_validated, "two validators said yes and the measurement does not count");
    BOOST_CHECK_EQUAL(Record(measured).validators.size(), 2U);
    // Both invitations have served, and nobody else is asked.
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(uint256{201})->is_used);
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(uint256{202})->is_used);
    BOOST_CHECK(Drawn(measured, t0 + 1200).empty());
}

BOOST_FIXTURE_TEST_CASE(two_validators_who_say_no_keep_a_measurement_from_counting, ValidationSetup)
{
    const uint256 measured{Measured()};
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/false, t0 + 600));
    BOOST_CHECK(Answer(measured, m_v2, /*yes=*/false, t0 + 1200));
    BOOST_CHECK(!Record(measured).is_validated);
    BOOST_CHECK_MESSAGE(Record(measured).validators.empty(), "a validator who said no is listed among those who validated the measurement");
    // Decided: nobody else is asked.
    BOOST_CHECK(Drawn(measured, t0 + 1200).empty());
}

BOOST_FIXTURE_TEST_CASE(a_validation_from_someone_not_invited_is_not_read, ValidationSetup)
{
    const uint256 measured{Measured(1)};
    const uint256 other{Measured(2)};
    BOOST_REQUIRE(measured != other);
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    Seat(other, m_v3, 3, t0 + DAY);
    // A verified user who holds no invitation to validate this measurement.
    BOOST_CHECK_MESSAGE(!Answer(measured, m_stranger, /*yes=*/true, t0 + 600), "a validation from a user who was not invited is accepted");
    // The measurer, about their own measurement.
    BOOST_CHECK_MESSAGE(!Answer(measured, m_measurer, /*yes=*/true, t0 + 600), "the measurer validates their own measurement");
    // A validator invited for another measurement.
    BOOST_CHECK_MESSAGE(!Answer(measured, m_v3, /*yes=*/true, t0 + 600), "a validator invited for another measurement is accepted");
    BOOST_CHECK(Record(measured).validators.empty());
    BOOST_CHECK(!Record(measured).is_validated);
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(uint256{203})->is_used);
    // An invitation for a water price does not answer for an exchange rate.
    BOOST_CHECK(!Answer(measured, m_v1, /*yes=*/true, t0 + 600, OTransactions::OTxType::EXCHANGE_RATE));
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(uint256{201})->is_used);
    // The invited ones are read.
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
    BOOST_CHECK(Answer(other, m_v3, /*yes=*/true, t0 + 600));
    BOOST_CHECK_EQUAL(Record(measured).validators.size(), 1U);
    BOOST_CHECK_EQUAL(Record(other).validators.size(), 1U);
}

BOOST_FIXTURE_TEST_CASE(when_the_two_disagree_a_third_is_drawn_and_the_majority_decides, ValidationSetup)
{
    for (const bool third_says_yes : {true, false}) {
        const int n{third_says_yes ? 1 : 2};
        const uint256 measured{Measured(n)};
        Seat(measured, m_v1, 10 * n + 1, t0 + DAY);
        Seat(measured, m_v2, 10 * n + 2, t0 + DAY);
        BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
        // One answer, one seat still out: not a disagreement, nobody is drawn.
        BOOST_CHECK(Drawn(measured, t0 + 600).empty());
        BOOST_CHECK(Answer(measured, m_v2, /*yes=*/false, t0 + 1200));
        BOOST_CHECK(!Record(measured).is_validated);
        // One yes and one no: the block draws one more, who neither measured nor answered.
        const auto drawn{Drawn(measured, t0 + 1200)};
        BOOST_REQUIRE_MESSAGE(drawn.size() == 1, "the two validators disagree and the block draws " << drawn.size() << " more, not 1");
        BOOST_CHECK(drawn[0] != m_measurer && drawn[0] != m_v1 && drawn[0] != m_v2);
        Seat(measured, drawn[0], 10 * n + 3, t0 + 2 * DAY);
        BOOST_CHECK(Drawn(measured, t0 + 1800).empty());
        BOOST_CHECK(Answer(measured, drawn[0], third_says_yes, t0 + 1800));
        BOOST_CHECK_MESSAGE(Record(measured).is_validated == third_says_yes, "the third validator said " << (third_says_yes ? "yes" : "no") << " and the majority did not decide");
        BOOST_CHECK_EQUAL(Record(measured).validators.size(), third_says_yes ? 2U : 1U);
        BOOST_CHECK(Drawn(measured, t0 + 1800).empty());
    }
}

BOOST_FIXTURE_TEST_CASE(an_answer_is_read_once_and_only_in_its_time, ValidationSetup)
{
    const uint256 measured{Measured()};
    Seat(measured, m_v1, 1, /*expires=*/t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    // One second after the time to answer, by the time of the block.
    BOOST_CHECK_MESSAGE(!Answer(measured, m_v1, /*yes=*/true, t0 + DAY + 1), "an answer that comes after its time is accepted");
    BOOST_CHECK(Record(measured).validators.empty());
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(uint256{201})->is_used);
    BOOST_CHECK(Answer(measured, m_v2, /*yes=*/true, t0 + 600));
    // The same validator again, with another answer or the same one: not read.
    BOOST_CHECK_MESSAGE(!Answer(measured, m_v2, /*yes=*/true, t0 + 1200), "a second answer of the same validator is accepted");
    BOOST_CHECK(!Answer(measured, m_v2, /*yes=*/false, t0 + 1200));
    BOOST_CHECK_EQUAL(Record(measured).validators.size(), 1U);
    BOOST_CHECK(!Record(measured).is_validated);
    // At the last second of its time.
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + DAY));
    BOOST_CHECK(Record(measured).is_validated);
}

BOOST_FIXTURE_TEST_CASE(an_exchange_rate_is_validated_like_a_water_price, ValidationSetup)
{
    OMeasurement::ExchangeRateMeasurement rate;
    rate.measurement_id = uint256{77};
    rate.submitter = m_measurer;
    rate.from_currency = "OUSD";
    rate.to_currency = "USD";
    rate.exchange_rate = 1.0;
    rate.timestamp = t0;
    rate.block_height = 102;
    rate.invite_id = uint256{78};
    BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(rate.measurement_id, rate));
    const auto type{OMeasurement::MeasurementType::ONLINE_EXCHANGE_VALIDATION};
    Seat(rate.measurement_id, m_v1, 1, t0 + DAY, type);
    Seat(rate.measurement_id, m_v2, 2, t0 + DAY, type);
    // An invitation for an exchange rate does not answer for a water price.
    BOOST_CHECK(!Answer(rate.measurement_id, m_v1, /*yes=*/true, t0 + 600));
    BOOST_CHECK(Answer(rate.measurement_id, m_v1, /*yes=*/true, t0 + 600, OTransactions::OTxType::EXCHANGE_RATE));
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadExchangeRate(rate.measurement_id)->is_validated);
    BOOST_CHECK(Answer(rate.measurement_id, m_v2, /*yes=*/true, t0 + 600, OTransactions::OTxType::EXCHANGE_RATE));
    BOOST_CHECK_MESSAGE(OMeasurement::g_measurement_db->ReadExchangeRate(rate.measurement_id)->is_validated,
                        "two validators said yes and the exchange rate does not count");

    // Issue #16: the next block pays it and marks it paid; off the chain, it is owed again.
    const auto paying{NewBlock({})};
    BOOST_CHECK_EQUAL(OConsensus::ReadCoinbasePay(paying->vtx[0]->vout).outputs.size(), 4U);
    BOOST_REQUIRE(Submit(paying));
    BOOST_CHECK_MESSAGE(OMeasurement::g_measurement_db->ReadExchangeRate(rate.measurement_id)->is_paid, "an exchange rate a block paid is not marked paid");
    DisconnectTip();
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadExchangeRate(rate.measurement_id)->is_paid);
    ReconnectTip();
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadExchangeRate(rate.measurement_id)->is_paid);
}

// What the record and the database keep, answer after answer.
// What a block owes (issue #16): the answers the node reads make a measurement
// owed, to its measurer and to the validators who said yes. An online water
// price in a currency of a few users: 12 O x 4 and 7 O x 4. Nothing is paid
// yet; this is the list the next change puts in the block.
BOOST_FIXTURE_TEST_CASE(the_second_yes_makes_a_measurement_owed_to_its_measurer_and_validators, ValidationSetup)
{
    const auto owed{[](int64_t previous_block_time) {
        return OMeasurement::BlockPayments(*OConsensus::g_brightid_db, *OMeasurement::g_measurement_db, previous_block_time);
    }};
    const uint256 measured{Measured()};
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    BOOST_CHECK(owed(t0).empty());
    BOOST_CHECK(Answer(measured, m_v2, /*yes=*/true, t0 + 600));
    BOOST_CHECK_MESSAGE(owed(t0 + 600).empty(), "a measurement is owed after one yes");
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 1200));

    const auto payments{owed(t0 + 1200)};
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    BOOST_CHECK(payments[0].payee == m_measurer && payments[0].work == OMeasurementPay::Work::MEASUREMENT);
    BOOST_CHECK_EQUAL(payments[0].amount, 4800);
    // The validators in the order their answers were read.
    BOOST_CHECK(payments[1].payee == m_v2 && payments[1].work == OMeasurementPay::Work::VALIDATION);
    BOOST_CHECK(payments[2].payee == m_v1 && payments[2].work == OMeasurementPay::Work::VALIDATION);
    BOOST_CHECK_EQUAL(payments[1].amount, 2800);
    BOOST_CHECK_EQUAL(payments[2].amount, 2800);
    for (const auto& payment : payments) {
        BOOST_CHECK(payment.measurement_id == measured);
        BOOST_CHECK_EQUAL(payment.o_currency, "OUSD");
        BOOST_CHECK(!payment.offline);
    }
    BOOST_CHECK(!Record(measured).is_paid);
}

// The block carries the payments (issue #16). The block built on a state in
// which a measurement is owed carries, on its reward transaction, the payments
// of its measurer and of its two validators; the node that accepts the block
// marks the measurement paid, so the block after carries nothing for it; taking
// the block off the chain makes it owed again.
// Before: no block carried a payment and nothing was ever marked paid.
BOOST_FIXTURE_TEST_CASE(the_block_after_the_second_yes_carries_the_payments, ValidationSetup)
{
    const auto owed{[this] {
        return OMeasurement::BlockPayments(*OConsensus::g_brightid_db, *OMeasurement::g_measurement_db, TipTime());
    }};
    const uint256 measured{Measured()};
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    BOOST_REQUIRE(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
    BOOST_REQUIRE(Answer(measured, m_v2, /*yes=*/true, t0 + 1200));
    const std::vector<CTxOut> expected{OMeasurement::PaymentOutputs(owed())};
    BOOST_REQUIRE_EQUAL(expected.size(), 4U); // the marker of OUSD and three payments
    const uint256 state_before{OMeasurement::g_measurement_db->GetStateHash()};

    const auto block{NewBlock({})};
    const OConsensus::CoinbasePay carried{OConsensus::ReadCoinbasePay(block->vtx[0]->vout)};
    BOOST_CHECK_MESSAGE(carried.well_formed && carried.outputs == expected,
                        "the block built after the second yes carries " << carried.outputs.size() << " payment outputs, not " << expected.size());
    BOOST_CHECK_EQUAL(carried.total, 4800 + 2800 + 2800);
    BOOST_REQUIRE(Submit(block));
    BOOST_CHECK_MESSAGE(Record(measured).is_paid, "the block that carries the payments of a measurement does not mark it paid");
    BOOST_CHECK(owed().empty());

    // The block after carries nothing for it.
    const auto next{NewBlock({})};
    BOOST_CHECK(OConsensus::ReadCoinbasePay(next->vtx[0]->vout).outputs.empty());

    // Off the chain: owed again, the database as it was. Back on: paid.
    DisconnectTip();
    BOOST_CHECK(!Record(measured).is_paid);
    BOOST_CHECK(OMeasurement::PaymentOutputs(owed()) == expected);
    BOOST_CHECK(OMeasurement::g_measurement_db->GetStateHash() == state_before);
    ReconnectTip();
    BOOST_CHECK_MESSAGE(Record(measured).is_paid, "the block put back on the chain does not mark the measurement paid");
}

// What every node refuses (issue #16): a block whose reward transaction does
// not carry exactly the payments owed after the block before. The miner's own
// limit still holds beside them.
BOOST_FIXTURE_TEST_CASE(a_block_is_refused_unless_it_carries_the_payments_owed, ValidationSetup)
{
    const auto verdict{[this](const CBlock& built, const std::function<void(CMutableTransaction&)>& change) {
        CBlock block{built};
        CMutableTransaction coinbase{*block.vtx[0]};
        change(coinbase);
        block.vtx[0] = MakeTransactionRef(std::move(coinbase));
        LOCK(cs_main);
        BlockValidationState state;
        if (TestBlockValidity(state, Params(), m_node.chainman->ActiveChainstate(), block, m_node.chainman->ActiveChain().Tip(),
                              /*fCheckPOW=*/false, /*fCheckMerkleRoot=*/false)) return std::string{"accepted"};
        return state.GetRejectReason();
    }};
    const auto first_marker{[](const CMutableTransaction& coinbase) {
        std::string currency;
        uint32_t count{0};
        for (size_t i = 0; i < coinbase.vout.size(); ++i) {
            if (OConsensus::ReadPayMarker(coinbase.vout[i].scriptPubKey, currency, count) == OConsensus::PayMarkerKind::MARKER) return i;
        }
        BOOST_FAIL("the reward transaction holds no marker of payments");
        return size_t{0};
    }};
    const CScript somebody_else{GetScriptForDestination(PKHash(m_stranger))};

    // Nothing is owed: a block that pays somebody is refused.
    const auto nothing_owed{NewBlock({})};
    BOOST_CHECK(OConsensus::ReadCoinbasePay(nothing_owed->vtx[0]->vout).outputs.empty());
    BOOST_CHECK_EQUAL(verdict(*nothing_owed, [](CMutableTransaction&) {}), "accepted");
    BOOST_CHECK_EQUAL(verdict(*nothing_owed, [&](CMutableTransaction& cb) {
        cb.vout.emplace_back(0, OConsensus::PayMarkerScript("OUSD", 1));
        cb.vout.emplace_back(4800, somebody_else);
    }), "bad-o-pay-mismatch");

    const uint256 measured{Measured()};
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    BOOST_REQUIRE(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
    BOOST_REQUIRE(Answer(measured, m_v2, /*yes=*/true, t0 + 1200));
    const auto block{NewBlock({})};
    BOOST_REQUIRE_EQUAL(OConsensus::ReadCoinbasePay(block->vtx[0]->vout).outputs.size(), 4U);
    BOOST_CHECK_EQUAL(verdict(*block, [](CMutableTransaction&) {}), "accepted");

    const std::string refused{"bad-o-pay-mismatch"};
    // None of them.
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) {
        const size_t at{first_marker(cb)};
        cb.vout.erase(cb.vout.begin() + at, cb.vout.begin() + at + 4);
    }), refused);
    // None of them, and their coins to the miner.
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) {
        const size_t at{first_marker(cb)};
        cb.vout.erase(cb.vout.begin() + at, cb.vout.begin() + at + 4);
        cb.vout[0].nValue += 4800 + 2800 + 2800;
    }), refused);
    // One coin more for the measurer; one coin less for a validator.
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) { cb.vout[first_marker(cb) + 1].nValue += 1; }), refused);
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) { cb.vout[first_marker(cb) + 3].nValue -= 1; }), refused);
    // A payment to somebody else.
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) { cb.vout[first_marker(cb) + 2].scriptPubKey = somebody_else; }), refused);
    // Two payments the other way round.
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) {
        const size_t at{first_marker(cb)};
        std::swap(cb.vout[at + 1], cb.vout[at + 2]);
    }), refused);
    // Another currency on the marker.
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) { cb.vout[first_marker(cb)].scriptPubKey = OConsensus::PayMarkerScript("OEUR", 3); }), refused);
    // One payment more, announced by the marker.
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) {
        const size_t at{first_marker(cb)};
        cb.vout[at].scriptPubKey = OConsensus::PayMarkerScript("OUSD", 4);
        cb.vout.insert(cb.vout.begin() + at + 4, CTxOut{2800, somebody_else});
    }), refused);
    // A marker that announces more payments than follow it cannot be read.
    BOOST_CHECK_EQUAL(verdict(*block, [&](CMutableTransaction& cb) { cb.vout[first_marker(cb)].scriptPubKey = OConsensus::PayMarkerScript("OUSD", 400); }),
                      "bad-o-pay-malformed");
    // The right payments, and one coin more for the miner: the miner's limit holds beside them.
    BOOST_CHECK_EQUAL(verdict(*block, [](CMutableTransaction& cb) { cb.vout[0].nValue += 1; }), "bad-cb-amount");
    // The right payments and a miner who takes less: accepted, as without payments.
    BOOST_CHECK_EQUAL(verdict(*block, [](CMutableTransaction& cb) { cb.vout[0].nValue -= 1; }), "accepted");

    // A block this node has already applied is read again at startup, when
    // the state it was checked against is gone: its payments are not compared
    // again, their form still is, and what they create is still read.
    const auto changed{[&](const std::function<void(CMutableTransaction&)>& change) {
        CBlock other{*block};
        CMutableTransaction coinbase{*other.vtx[0]};
        change(coinbase);
        other.vtx[0] = MakeTransactionRef(std::move(coinbase));
        return other;
    }};
    const CBlock without{changed([&](CMutableTransaction& cb) {
        const size_t at{first_marker(cb)};
        cb.vout.erase(cb.vout.begin() + at, cb.vout.begin() + at + 4);
    })};
    const CBlock unreadable{changed([&](CMutableTransaction& cb) { cb.vout[first_marker(cb)].scriptPubKey = OConsensus::PayMarkerScript("OUSD", 400); })};
    OConsensus::CoinbasePay pay;
    BlockValidationState applied, compared, form, as_built;
    BOOST_CHECK(OMeasurement::CheckBlockPayments(without, TipTime(), /*recompute=*/false, pay, applied));
    BOOST_CHECK(applied.IsValid());
    BOOST_CHECK(!OMeasurement::CheckBlockPayments(without, TipTime(), /*recompute=*/true, pay, compared));
    BOOST_CHECK_EQUAL(compared.GetRejectReason(), "bad-o-pay-mismatch");
    BOOST_CHECK(!OMeasurement::CheckBlockPayments(unreadable, TipTime(), /*recompute=*/false, pay, form));
    BOOST_CHECK_EQUAL(form.GetRejectReason(), "bad-o-pay-malformed");
    BOOST_CHECK(OMeasurement::CheckBlockPayments(*block, TipTime(), /*recompute=*/false, pay, as_built));
    BOOST_CHECK_EQUAL(pay.total, 4800 + 2800 + 2800);
}

// A measurement its validators refuse is owed to nobody; nor one the third
// validator turns down. With two yes of three, the one who said no is not paid.
BOOST_FIXTURE_TEST_CASE(a_refused_measurement_is_owed_to_nobody, ValidationSetup)
{
    const auto owed{[](int64_t previous_block_time) {
        return OMeasurement::BlockPayments(*OConsensus::g_brightid_db, *OMeasurement::g_measurement_db, previous_block_time);
    }};
    const uint256 refused{Measured(1)};
    Seat(refused, m_v1, 1, t0 + DAY);
    Seat(refused, m_v2, 2, t0 + DAY);
    BOOST_CHECK(Answer(refused, m_v1, /*yes=*/false, t0 + 600));
    BOOST_CHECK(Answer(refused, m_v2, /*yes=*/false, t0 + 1200));
    BOOST_CHECK(owed(t0 + 1200).empty());

    const uint256 split{Measured(2)};
    Seat(split, m_v1, 3, t0 + DAY);
    Seat(split, m_v2, 4, t0 + DAY);
    BOOST_CHECK(Answer(split, m_v1, /*yes=*/true, t0 + 600));
    BOOST_CHECK(Answer(split, m_v2, /*yes=*/false, t0 + 1200));
    BOOST_CHECK(owed(t0 + 1200).empty());
    Seat(split, m_v3, 5, t0 + DAY);
    BOOST_CHECK(Answer(split, m_v3, /*yes=*/true, t0 + 1800));
    const auto payments{owed(t0 + 1800)};
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    BOOST_CHECK(payments[0].payee == m_measurer);
    BOOST_CHECK(payments[1].payee == m_v1);
    BOOST_CHECK(payments[2].payee == m_v3);
}

BOOST_FIXTURE_TEST_CASE(the_record_keeps_who_said_yes_and_who_said_no, ValidationSetup)
{
    const auto waiting{[] {
        std::vector<std::pair<uint256, int>> found;
        OMeasurement::g_measurement_db->ForEachAwaitingValidators([&](const OMeasurement::CMeasurementDB::AwaitingValidation& w) {
            found.emplace_back(w.measurement_id, w.seats_needed);
            return true;
        });
        return found;
    }};
    const uint256 measured{Measured()};
    BOOST_REQUIRE_EQUAL(waiting().size(), 1U);
    BOOST_CHECK_EQUAL(waiting()[0].second, 2);
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    BOOST_CHECK(waiting().empty());
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadValidationSeat(measured, m_v1).has_value());
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadValidationSeat(measured, m_v3).has_value());
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadValidationSeat(uint256{55}, m_v1).has_value());

    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/false, t0 + 600));
    BOOST_CHECK(Record(measured).validators.empty());
    BOOST_REQUIRE_EQUAL(Record(measured).validators_against.size(), 1U);
    BOOST_CHECK(Record(measured).validators_against[0] == m_v1);
    BOOST_CHECK(waiting().empty());

    BOOST_CHECK(Answer(measured, m_v2, /*yes=*/true, t0 + 600));
    BOOST_REQUIRE_EQUAL(Record(measured).validators.size(), 1U);
    BOOST_CHECK(Record(measured).validators[0] == m_v2);
    // One yes, one no: it waits again, for a third seat.
    BOOST_REQUIRE_EQUAL(waiting().size(), 1U);
    BOOST_CHECK(waiting()[0].first == measured);
    BOOST_CHECK_EQUAL(waiting()[0].second, 3);

    Seat(measured, m_v3, 3, t0 + DAY);
    BOOST_CHECK(waiting().empty());
    BOOST_CHECK(Answer(measured, m_v3, /*yes=*/false, t0 + 600));
    BOOST_CHECK_EQUAL(Record(measured).validators_against.size(), 2U);
    BOOST_CHECK(!Record(measured).is_validated);
    BOOST_CHECK(waiting().empty());
    // Refused for good: a later answer finds no seat to hold.
    BOOST_CHECK(!Answer(measured, m_stranger, /*yes=*/true, t0 + 600));
    BOOST_CHECK(!Record(measured).is_validated);
}

// The rule, in numbers.
BOOST_AUTO_TEST_CASE(what_the_answers_of_the_validators_call_for)
{
    using OMeasurement::ValidationAccepts;
    using OMeasurement::ValidationRefuses;
    using OMeasurement::ValidationSeatsNeeded;
    BOOST_CHECK_EQUAL(ValidationSeatsNeeded(0, 0), 2);
    BOOST_CHECK_EQUAL(ValidationSeatsNeeded(1, 0), 2);
    BOOST_CHECK_EQUAL(ValidationSeatsNeeded(0, 1), 2);
    BOOST_CHECK_EQUAL(ValidationSeatsNeeded(1, 1), 3);
    BOOST_CHECK_EQUAL(ValidationSeatsNeeded(2, 0), 0);
    BOOST_CHECK_EQUAL(ValidationSeatsNeeded(0, 2), 0);
    BOOST_CHECK_EQUAL(ValidationSeatsNeeded(2, 1), 0);
    BOOST_CHECK_EQUAL(ValidationSeatsNeeded(1, 2), 0);
    BOOST_CHECK(!ValidationAccepts(1, 0) && !ValidationAccepts(1, 1) && ValidationAccepts(2, 0) && ValidationAccepts(2, 1) && !ValidationAccepts(1, 2));
    BOOST_CHECK(!ValidationRefuses(0, 1) && !ValidationRefuses(1, 1) && ValidationRefuses(0, 2) && ValidationRefuses(1, 2) && !ValidationRefuses(2, 1));
}

// The averages every node computes read only the measurements that count.
BOOST_FIXTURE_TEST_CASE(an_average_reads_only_the_measurements_that_count, ValidationSetup)
{
    const auto& system{OMeasurement::g_measurement_system};
    const uint256 measured{Measured()};
    OMeasurement::ExchangeRateMeasurement rate;
    rate.measurement_id = uint256{77};
    rate.submitter = m_measurer;
    rate.from_currency = "OUSD";
    rate.to_currency = "USD";
    rate.exchange_rate = 1.0;
    rate.timestamp = t0;
    rate.block_height = 102;
    rate.invite_id = uint256{78};
    BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(rate.measurement_id, rate));
    const auto type{OMeasurement::MeasurementType::ONLINE_EXCHANGE_VALIDATION};
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    Seat(rate.measurement_id, m_v1, 3, t0 + DAY, type);
    Seat(rate.measurement_id, m_v2, 4, t0 + DAY, type);

    BOOST_CHECK_MESSAGE(!system.GetAverageWaterPriceWithConfidenceAt("USD", 7, t0 + 600).has_value(), "a water price is averaged before its validations");
    BOOST_CHECK_MESSAGE(!system.GetAverageExchangeRateWithConfidenceAt("OUSD", "USD", 7, t0 + 600).has_value(), "an exchange rate is averaged before its validations");
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
    BOOST_CHECK(Answer(rate.measurement_id, m_v1, /*yes=*/true, t0 + 600, OTransactions::OTxType::EXCHANGE_RATE));
    BOOST_CHECK(!system.GetAverageWaterPriceWithConfidenceAt("USD", 7, t0 + 600).has_value());
    BOOST_CHECK(!system.GetAverageExchangeRateWithConfidenceAt("OUSD", "USD", 7, t0 + 600).has_value());
    BOOST_CHECK(Answer(measured, m_v2, /*yes=*/true, t0 + 600));
    BOOST_CHECK(Answer(rate.measurement_id, m_v2, /*yes=*/true, t0 + 600, OTransactions::OTxType::EXCHANGE_RATE));
    const auto water_average{system.GetAverageWaterPriceWithConfidenceAt("USD", 7, t0 + 600)};
    BOOST_REQUIRE(water_average.has_value());
    BOOST_CHECK_EQUAL(water_average->measurement_count, 1);
    const auto rate_average{system.GetAverageExchangeRateWithConfidenceAt("OUSD", "USD", 7, t0 + 600)};
    BOOST_REQUIRE(rate_average.has_value());
    BOOST_CHECK_EQUAL(rate_average->measurement_count, 1);

    // A second water price, refused by its two validators, changes nothing in the average.
    const uint256 refused{Measured(2)};
    Seat(refused, m_v1, 5, t0 + DAY);
    Seat(refused, m_v2, 6, t0 + DAY);
    BOOST_CHECK(Answer(refused, m_v1, /*yes=*/false, t0 + 600));
    BOOST_CHECK(Answer(refused, m_v2, /*yes=*/false, t0 + 600));
    BOOST_CHECK_EQUAL(system.GetAverageWaterPriceWithConfidenceAt("USD", 7, t0 + 600)->measurement_count, 1);
}

// An exchange rate goes the same way: stored without counting, two validators, a third when they disagree.
BOOST_FIXTURE_TEST_CASE(an_exchange_rate_waits_for_its_validators_too, ValidationSetup)
{
    OMeasurement::MeasurementInvite invite;
    invite.invite_id = uint256{90};
    invite.invited_user = m_measurer;
    invite.type = OMeasurement::MeasurementType::EXCHANGE_RATE;
    invite.currency_code = "USD";
    invite.created_at = t0;
    invite.expires_at = t0 + DAY;
    BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(invite.invite_id, invite));
    OTransactions::CExchangeRateMeasurementData rate;
    rate.from_currency = "OUSD";
    rate.to_currency = "USD";
    rate.exchange_rate = 1'000'000;
    rate.measurer = m_measurer;
    rate.timestamp = t0;
    rate.invite_id = invite.invite_id;
    rate.proof_data = "https://example.org/ousd-usd";
    Sign(rate);
    BOOST_REQUIRE(OConsensus::ProcessExchangeRateMeasurement(rate, CTransaction{Carry(rate.ToScript())}, 102, t0));
    const uint256 measured{rate.GetHash()};
    BOOST_CHECK_MESSAGE(!OMeasurement::g_measurement_db->ReadExchangeRate(measured)->is_validated, "an exchange rate counts the moment it is stored");
    BOOST_CHECK_EQUAL(Drawn(measured, t0).size(), 2U);

    const auto type{OMeasurement::MeasurementType::ONLINE_EXCHANGE_VALIDATION};
    Seat(measured, m_v1, 1, t0 + DAY, type);
    Seat(measured, m_v2, 2, t0 + DAY, type);
    BOOST_CHECK(Drawn(measured, t0).empty());
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 600, OTransactions::OTxType::EXCHANGE_RATE));
    BOOST_CHECK(Answer(measured, m_v2, /*yes=*/false, t0 + 600, OTransactions::OTxType::EXCHANGE_RATE));
    const auto drawn{Drawn(measured, t0 + 600)};
    BOOST_REQUIRE_MESSAGE(drawn.size() == 1, "the two validators of an exchange rate disagree and the block draws " << drawn.size() << " more, not 1");
    BOOST_CHECK(drawn[0] != m_measurer && drawn[0] != m_v1 && drawn[0] != m_v2);
}

// The whole way, through blocks: a block invites the measurer, the measurement
// is stored and does not count, the next block invites two validators, their
// answers arrive in a block and the measurement counts. The block that carried
// the answers leaves the chain: the measurement does not count any more and
// the two invitations can serve again. It comes back: the same state.
BOOST_FIXTURE_TEST_CASE(the_answers_arrive_in_a_block_and_leave_with_it, ValidationSetup)
{
    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    BOOST_REQUIRE(Submit(inviting));
    uint256 invite_id;
    for (const auto& invitation : CoinbaseInvitations(*inviting)) {
        if (invitation.measurement_type == 0x02 && invitation.invited_user.GetPubKey() == m_measurer) invite_id = invitation.invite_id;
    }
    BOOST_REQUIRE(!invite_id.IsNull());

    SpendChain chain{m_spendable, m_spendable_value};
    const auto water{Water(invite_id, m_measurer, t0 + 100)};
    const uint256 measured{water.GetHash()};
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(water.ToScript())}, t0 + 600)));
    BOOST_CHECK_MESSAGE(!Record(measured).is_validated, "a measurement counts the moment its block is connected");

    // The next block carries the two invitations to validate it.
    SetMockTime(t0 + 1200);
    const auto seating{NewBlock({}, t0 + 1200)};
    std::vector<OTransactions::CMeasurementInviteData> seats;
    for (const auto& invitation : CoinbaseInvitations(*seating)) {
        if (invitation.measurement_id == measured) seats.push_back(invitation);
    }
    BOOST_REQUIRE_EQUAL(seats.size(), 2U);
    BOOST_REQUIRE(Submit(seating));

    std::vector<CMutableTransaction> answers;
    for (const auto& seat : seats) {
        OTransactions::CMeasurementValidationData data;
        data.measurement_id = measured;
        data.measurement_type = OTransactions::OTxType::WATER_PRICE;
        data.validator = seat.invited_user.GetPubKey();
        data.validation_result = true;
        data.timestamp = t0 + 1300;
        data.validation_notes = "source page checked";
        BOOST_REQUIRE(OTransactions::SignOMessageHash(m_keys.at(seat.invited_user.GetPubKey()), data.GetHash(), data.signature));
        answers.push_back(chain.Carry(data.ToScript()));
    }
    SetMockTime(t0 + 1800);
    BOOST_REQUIRE(Submit(NewBlock(answers, t0 + 1800)));
    BOOST_CHECK_MESSAGE(Record(measured).is_validated, "two invited validators said yes in a block and the measurement does not count");
    BOOST_CHECK_EQUAL(Record(measured).validators.size(), 2U);
    for (const auto& seat : seats) BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(seat.invite_id)->is_used);
    const auto with_answers{StateHashes()};

    DisconnectTip();
    BOOST_CHECK(!Record(measured).is_validated);
    BOOST_CHECK(Record(measured).validators.empty());
    for (const auto& seat : seats) BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(seat.invite_id)->is_used);
    ReconnectTip();
    BOOST_CHECK(StateHashes() == with_answers);

    // Nobody else is asked for it.
    SetMockTime(t0 + 2400);
    const auto paying{NewBlock({}, t0 + 2400)};
    for (const auto& invitation : CoinbaseInvitations(*paying)) BOOST_CHECK(invitation.measurement_id != measured);

    // Issue #16: the block that carried the answers paid nothing for them
    // (what a block pays is what was owed after the block before); the next
    // one carries the three payments, which become coins of the people paid.
    BOOST_CHECK(!Record(measured).is_paid);
    const OConsensus::CoinbasePay carried{OConsensus::ReadCoinbasePay(paying->vtx[0]->vout)};
    BOOST_REQUIRE_EQUAL(carried.outputs.size(), 4U);
    BOOST_REQUIRE(Submit(paying));
    BOOST_CHECK(Record(measured).is_paid);
    int coins_of_the_measurer{0};
    for (uint32_t i = 0; i < paying->vtx[0]->vout.size(); ++i) {
        if (!carried.is_pay[i] || paying->vtx[0]->vout[i].nValue == 0) continue;
        LOCK(cs_main);
        const auto coin{m_node.chainman->ActiveChainstate().CoinsTip().GetCoin(COutPoint{paying->vtx[0]->GetHash(), i})};
        BOOST_REQUIRE_MESSAGE(coin.has_value(), "a payment a block carried is not a coin");
        BOOST_CHECK(coin->out == paying->vtx[0]->vout[i]);
        if (coin->out.scriptPubKey == GetScriptForDestination(PKHash(m_measurer))) ++coins_of_the_measurer;
    }
    BOOST_CHECK_EQUAL(coins_of_the_measurer, 1);
    SetMockTime(t0 + 3000);
    BOOST_CHECK(OConsensus::ReadCoinbasePay(NewBlock({}, t0 + 3000)->vtx[0]->vout).outputs.empty());
}

// ---------------------------------------------------------------------------
// Issue #19, third part: a validator who does not answer is replaced. The
// seat of an invitation that was not answered in its time is given up by the
// first block dated after that time, and the block after it draws somebody
// else: never the measurer, never anybody who already held a seat of this
// measurement, the silent ones included.
// ---------------------------------------------------------------------------

BOOST_FIXTURE_TEST_CASE(a_validator_who_does_not_answer_is_replaced, ValidationSetup)
{
    const auto for_measured{[&](const CBlock& block, const uint256& measured) {
        std::vector<OTransactions::CMeasurementInviteData> seats;
        for (const auto& invitation : CoinbaseInvitations(block)) {
            if (invitation.measurement_id == measured) seats.push_back(invitation);
        }
        return seats;
    }};
    const auto answer{[&](SpendChain& chain, const uint256& measured, const CPubKey& validator, bool yes, int64_t when) {
        OTransactions::CMeasurementValidationData data;
        data.measurement_id = measured;
        data.measurement_type = OTransactions::OTxType::WATER_PRICE;
        data.validator = validator;
        data.validation_result = yes;
        data.timestamp = when;
        data.validation_notes = "source page checked";
        BOOST_REQUIRE(OTransactions::SignOMessageHash(m_keys.at(validator), data.GetHash(), data.signature));
        return chain.Carry(data.ToScript());
    }};

    SetMockTime(t0);
    const auto inviting{NewBlock({}, t0)};
    BOOST_REQUIRE(Submit(inviting));
    uint256 invite_id;
    for (const auto& invitation : CoinbaseInvitations(*inviting)) {
        if (invitation.measurement_type == 0x02 && invitation.invited_user.GetPubKey() == m_measurer) invite_id = invitation.invite_id;
    }
    BOOST_REQUIRE(!invite_id.IsNull());

    SpendChain chain{m_spendable, m_spendable_value};
    const auto water{Water(invite_id, m_measurer, t0 + 100)};
    const uint256 measured{water.GetHash()};
    SetMockTime(t0 + 600);
    BOOST_REQUIRE(Submit(NewBlock({chain.Carry(water.ToScript())}, t0 + 600)));

    // The two validators the next block seats. Neither answers.
    const int64_t seated_at{t0 + 1200};
    SetMockTime(seated_at);
    const auto seating{NewBlock({}, seated_at)};
    const auto first{for_measured(*seating, measured)};
    BOOST_REQUIRE_EQUAL(first.size(), 2U);
    BOOST_REQUIRE(Submit(seating));
    const int64_t over{seated_at + OMeasurement::InvitationAnswerSeconds(first[0].measurement_type)};
    for (const auto& seat : first) BOOST_REQUIRE_EQUAL(OMeasurement::g_measurement_db->ReadInvite(seat.invite_id)->expires_at, over);

    // At the last second of their time they still hold their seats: nobody else is asked.
    SetMockTime(over);
    const auto last_second{NewBlock({}, over)};
    BOOST_CHECK(for_measured(*last_second, measured).empty());
    BOOST_REQUIRE(Submit(last_second));
    const auto before{StateHashes()};

    // The first block dated after their time. It was built from the state of the
    // block before, at the last second: it invites nobody for this measurement yet.
    SetMockTime(over + 1);
    const auto after_time{NewBlock({}, over + 1)};
    BOOST_CHECK(for_measured(*after_time, measured).empty());
    BOOST_REQUIRE(Submit(after_time));
    const auto given_up{StateHashes()};

    // The block after it draws two others.
    SetMockTime(over + 600);
    const auto replacing{NewBlock({}, over + 600)};
    const auto second{for_measured(*replacing, measured)};
    BOOST_REQUIRE_MESSAGE(second.size() == 2U, "two validators let their time pass without an answer and the next block invites "
                                                   << second.size() << " others, not 2");
    for (const auto& seat : second) {
        const CPubKey user{seat.invited_user.GetPubKey()};
        BOOST_CHECK_MESSAGE(user != m_measurer, "the measurer is drawn to replace a validator of their own measurement");
        BOOST_CHECK_MESSAGE(user != first[0].invited_user.GetPubKey() && user != first[1].invited_user.GetPubKey(),
                            "a validator who did not answer is drawn again for the same measurement");
        BOOST_CHECK_EQUAL(seat.measurement_type, first[0].measurement_type);
    }
    BOOST_CHECK(second[0].invited_user.GetPubKey() != second[1].invited_user.GetPubKey());

    // Removing the block that gave the seats up puts them back, and the block is applied the same a second time.
    DisconnectTip();
    BOOST_CHECK(StateHashes() == before);
    SetMockTime(over);
    BOOST_CHECK(for_measured(*NewBlock({}, over), measured).empty());
    ReconnectTip();
    BOOST_CHECK(StateHashes() == given_up);

    SetMockTime(over + 600);
    BOOST_REQUIRE(Submit(replacing));
    // Seated once: the following block asks nobody else.
    SetMockTime(over + 1200);
    BOOST_CHECK(for_measured(*NewBlock({}, over + 1200), measured).empty());

    // The two who replace them say yes; one of the first two answers no, after their time: not read.
    std::vector<CMutableTransaction> answers;
    answers.push_back(answer(chain, measured, first[0].invited_user.GetPubKey(), /*yes=*/false, over + 1300));
    for (const auto& seat : second) answers.push_back(answer(chain, measured, seat.invited_user.GetPubKey(), /*yes=*/true, over + 1300));
    BOOST_REQUIRE(Submit(NewBlock(answers, over + 1200)));
    BOOST_CHECK_MESSAGE(Record(measured).is_validated, "the two validators who replaced the silent ones said yes and the measurement does not count");
    BOOST_CHECK_EQUAL(Record(measured).validators.size(), 2U);
    BOOST_CHECK_MESSAGE(Record(measured).validators_against.empty(), "the answer of a validator whose time is over is read");
    SetMockTime(over + 1800);
    BOOST_CHECK(for_measured(*NewBlock({}, over + 1800), measured).empty());
}

BOOST_FIXTURE_TEST_CASE(one_silent_validator_of_two_is_replaced_alone, ValidationSetup)
{
    const uint256 measured{Measured()};
    Seat(measured, m_v1, 1, /*expires=*/t0 + DAY);
    const uint256 silent{Seat(measured, m_v2, 2, t0 + 2 * DAY)};
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
    // The one who answered is never given up, whatever the date. The other, not before their own time is over.
    BOOST_CHECK(OMeasurement::g_measurement_db->SilentValidationSeats(t0 + 2 * DAY).empty());
    BOOST_CHECK_EQUAL(OConsensus::ReleaseSilentSeats(t0 + 2 * DAY), 0);
    BOOST_CHECK(Drawn(measured, t0 + 2 * DAY).empty());
    BOOST_CHECK_EQUAL(OConsensus::ReleaseSilentSeats(t0 + 2 * DAY + 1), 1);
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(silent)->is_expired);
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(uint256{201})->is_expired);
    // Given up once.
    BOOST_CHECK_EQUAL(OConsensus::ReleaseSilentSeats(t0 + 3 * DAY), 0);
    const auto drawn{Drawn(measured, t0 + 2 * DAY + 1)};
    BOOST_REQUIRE_MESSAGE(drawn.size() == 1, "one validator of two did not answer and the block draws " << drawn.size() << " others, not 1");
    BOOST_CHECK(drawn[0] != m_measurer && drawn[0] != m_v1 && drawn[0] != m_v2);
    // The silent one answers too late: not read, and their seat stays given up.
    BOOST_CHECK(!Answer(measured, m_v2, /*yes=*/false, t0 + 2 * DAY + 2));
    Seat(measured, drawn[0], 3, t0 + 4 * DAY);
    BOOST_CHECK(Drawn(measured, t0 + 2 * DAY + 600).empty());
    BOOST_CHECK(Answer(measured, drawn[0], /*yes=*/true, t0 + 2 * DAY + 600));
    BOOST_CHECK(Record(measured).is_validated);
    // Decided: the seat of a validator who never answered is of no use to anybody.
    BOOST_CHECK(Drawn(measured, t0 + 9 * DAY).empty());
}

BOOST_FIXTURE_TEST_CASE(a_disagreement_and_a_silent_third, ValidationSetup)
{
    const uint256 measured{Measured()};
    Seat(measured, m_v1, 1, t0 + DAY);
    Seat(measured, m_v2, 2, t0 + DAY);
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
    BOOST_CHECK(Answer(measured, m_v2, /*yes=*/false, t0 + 600));
    Seat(measured, m_v3, 3, t0 + 2 * DAY);
    BOOST_CHECK(Drawn(measured, t0 + 2 * DAY).empty());
    BOOST_CHECK_EQUAL(OConsensus::ReleaseSilentSeats(t0 + 2 * DAY + 1), 1);
    // The third did not answer: one other is drawn, the last person of the pool who had no seat.
    const auto drawn{Drawn(measured, t0 + 2 * DAY + 1)};
    BOOST_REQUIRE_EQUAL(drawn.size(), 1U);
    BOOST_CHECK(drawn[0] == m_stranger);
    Seat(measured, drawn[0], 4, t0 + 4 * DAY);
    BOOST_CHECK(Answer(measured, drawn[0], /*yes=*/false, t0 + 3 * DAY));
    BOOST_CHECK(!Record(measured).is_validated);
    BOOST_CHECK_EQUAL(Record(measured).validators_against.size(), 2U);
    BOOST_CHECK(Drawn(measured, t0 + 5 * DAY).empty());
}

BOOST_FIXTURE_TEST_CASE(a_measurement_nobody_answers_for_is_given_up, ValidationSetup)
{
    // Enough people for every seat one measurement may be given, and more.
    for (int i = 0; i < OMeasurement::VALIDATION_INVITATIONS_MAX_PER_MEASUREMENT + 2; ++i) AddUser("validation_test_more_" + std::to_string(i), 4000000000);
    const uint256 measured{Measured()};
    const auto waits{[&] {
        bool found{false};
        OMeasurement::g_measurement_db->ForEachAwaitingValidators([&](const OMeasurement::CMeasurementDB::AwaitingValidation& w) {
            found = found || w.measurement_id == measured;
            return true;
        });
        return found;
    }};
    std::set<CPubKey> seen;
    int given{0};
    int64_t now{t0 + 600};
    while (given < OMeasurement::VALIDATION_INVITATIONS_MAX_PER_MEASUREMENT) {
        BOOST_CHECK(waits());
        const auto drawn{Drawn(measured, now)};
        BOOST_REQUIRE_MESSAGE(drawn.size() == 2, "after " << given << " invitations nobody answered, the block draws " << drawn.size() << ", not 2");
        for (const CPubKey& user : drawn) {
            BOOST_CHECK_MESSAGE(seen.insert(user).second, "somebody who let their time pass is drawn again for the same measurement");
            Seat(measured, user, ++given, now + DAY);
        }
        BOOST_CHECK(!waits());
        now += DAY + 1;
        BOOST_CHECK_EQUAL(OConsensus::ReleaseSilentSeats(now), 2);
    }
    // As many invitations as one measurement may have, none answered: nobody else is asked, and it never counts.
    BOOST_CHECK_MESSAGE(Drawn(measured, now).empty(), "a measurement nobody answers for is offered for ever");
    BOOST_CHECK(!waits());
    BOOST_CHECK(!Record(measured).is_validated);
}

BOOST_FIXTURE_TEST_CASE(the_last_invitation_of_a_measurement_is_the_eighth, ValidationSetup)
{
    BOOST_CHECK_EQUAL(OMeasurement::VALIDATION_INVITATIONS_MAX_PER_MEASUREMENT, 8);
    for (int i = 0; i < 8; ++i) AddUser("validation_test_one_by_one_" + std::to_string(i), 4000000000);
    const uint256 measured{Measured()};
    // One validator says yes; the other seat is given to one silent person after another.
    Seat(measured, m_v1, 1, t0 + DAY);
    BOOST_CHECK(Answer(measured, m_v1, /*yes=*/true, t0 + 600));
    Seat(measured, m_v2, 2, t0 + DAY);
    int given{2};
    int64_t now{t0 + DAY + 1};
    BOOST_CHECK_EQUAL(OConsensus::ReleaseSilentSeats(now), 1);
    while (given < 8) {
        const auto drawn{Drawn(measured, now)};
        BOOST_REQUIRE_MESSAGE(drawn.size() == 1, "after " << given << " invitations the block draws " << drawn.size() << " for the seat that is free, not 1");
        Seat(measured, drawn[0], ++given, now + DAY);
        now += DAY + 1;
        BOOST_CHECK_EQUAL(OConsensus::ReleaseSilentSeats(now), 1);
    }
    BOOST_CHECK_MESSAGE(Drawn(measured, now).empty(), "a ninth invitation is drawn for one measurement");
    BOOST_CHECK(!Record(measured).is_validated);
    BOOST_CHECK_EQUAL(Record(measured).validators.size(), 1U);
}

BOOST_AUTO_TEST_SUITE_END()
