// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// Tests for issue #15: the identity and measurement databases are written only
// when a block joins the active chain, and what a block wrote is undone when
// the block is removed.
//
// The chain cases use a measurement invitation, the one O record a block can
// write today without an identity provider's signature: the invited user is
// put in the identity database by the test, the invitation travels in a real
// transaction of a real regtest block.

#include <chain.h>
#include <chainparams.h>
#include <coins.h>
#include <consensus/brightid_integration.h>
#include <consensus/merkle.h>
#include <consensus/o_block_undo.h>
#include <consensus/o_brightid_db.h>
#include <consensus/validation.h>
#include <key.h>
#include <measurement/o_measurement_db.h>
#include <node/context.h>
#include <node/miner.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/o_transactions.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/signalinterrupt.h>
#include <util/strencodings.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

const std::string USER_KEY{"state_on_accept_test_user"};

struct OStateSetup : public RegTestingSetup {
    std::unique_ptr<OConsensus::CIdentityUserDB> m_previous_identity_db;
    std::unique_ptr<OMeasurement::CMeasurementDB> m_previous_measurement_db;
    CPubKey m_user;
    COutPoint m_spendable;   //!< coinbase output of block 1, an OP_TRUE script
    CAmount m_spendable_value{0};

    OStateSetup()
    {
        m_previous_identity_db = std::move(OConsensus::g_brightid_db);
        m_previous_measurement_db = std::move(OMeasurement::g_measurement_db);
        OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        OMeasurement::g_measurement_db = std::make_unique<OMeasurement::CMeasurementDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);

        m_user = GenerateRandomKey().GetPubKey();
        VerifiedUser user;
        user.brightid_address = USER_KEY;
        user.context_id = "USA:OUSD";
        user.status = BrightIDStatus::VERIFIED;
        user.verification_timestamp = 1700000000;
        user.expiration_timestamp = 4000000000;
        user.is_active = true;
        BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(USER_KEY, user));
        BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(USER_KEY, HexStr(m_user)));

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

    ~OStateSetup()
    {
        OConsensus::g_brightid_db = std::move(m_previous_identity_db);
        OMeasurement::g_measurement_db = std::move(m_previous_measurement_db);
    }

    int Height() { return WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveHeight()); }

    std::pair<uint256, uint256> StateHashes() const
    {
        return {OConsensus::g_brightid_db->GetStateHash(), OMeasurement::g_measurement_db->GetStateHash()};
    }

    //! A transaction spending the mature coinbase and carrying an invitation for the test user.
    CMutableTransaction InviteTx(const uint256& invite_id) const
    {
        OTransactions::CMeasurementInviteData data;
        data.invite_id = invite_id;
        data.invited_user = m_user;
        data.measurement_type = 0x02;
        data.currency_code = "USD";
        data.created_at = 1700000000;
        data.expires_at = 1700000000 + 7 * 24 * 60 * 60;
        data.block_height = 102;
        BOOST_REQUIRE(data.IsValid());
        CMutableTransaction tx;
        tx.vin.emplace_back(m_spendable);
        tx.vout.emplace_back(0, data.ToScript());
        tx.vout.emplace_back(m_spendable_value - 10000, CScript() << OP_TRUE);
        return tx;
    }

    //! A block on the tip holding the given transactions. coinbase_extra > 0 makes the coinbase pay too much.
    std::shared_ptr<CBlock> NewBlock(const std::vector<CMutableTransaction>& txs, CAmount coinbase_extra = 0)
    {
        node::BlockAssembler::Options options;
        options.coinbase_output_script = CScript() << OP_TRUE;
        auto block = std::make_shared<CBlock>(
            node::BlockAssembler{m_node.chainman->ActiveChainstate(), m_node.mempool.get(), options}.CreateNewBlock()->block);
        for (const auto& tx : txs) block->vtx.push_back(MakeTransactionRef(tx));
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
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_state_on_accept_tests, OStateSetup)

// A block that only goes through the validity test (what the miner does for
// every template) writes nothing.
BOOST_AUTO_TEST_CASE(test_block_validity_writes_nothing)
{
    const uint256 invite_id{uint256::ONE};
    const auto block{NewBlock({InviteTx(invite_id)})};
    const auto before{StateHashes()};
    {
        LOCK(cs_main);
        BlockValidationState state;
        BOOST_REQUIRE_MESSAGE(TestBlockValidity(state, Params(), m_node.chainman->ActiveChainstate(), *block,
                                                m_node.chainman->ActiveChain().Tip(), /*fCheckPOW=*/true, /*fCheckMerkleRoot=*/true),
                              state.ToString());
    }
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value());
    BOOST_CHECK(StateHashes() == before);
}

// A block refused for a reason found after its transactions were read (here the
// coinbase pays too much) writes nothing.
BOOST_AUTO_TEST_CASE(refused_block_writes_nothing)
{
    const uint256 invite_id{uint256::ONE};
    const auto block{NewBlock({InviteTx(invite_id)}, /*coinbase_extra=*/1000 * COIN)};
    const auto before{StateHashes()};
    BOOST_REQUIRE(!Submit(block));
    BOOST_CHECK_EQUAL(Height(), 101);
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value());
    BOOST_CHECK(StateHashes() == before);
}

// An accepted block writes its record; removing the block puts both databases
// back exactly as they were.
BOOST_AUTO_TEST_CASE(connect_then_disconnect_returns_to_start)
{
    const uint256 invite_id{uint256::ONE};
    const auto block{NewBlock({InviteTx(invite_id)})};
    const auto before{StateHashes()};

    BOOST_REQUIRE(Submit(block));
    BOOST_REQUIRE_EQUAL(Height(), 102);
    BOOST_REQUIRE_MESSAGE(OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value(),
                          "the accepted block did not write its invitation: the other cases prove nothing");
    BOOST_CHECK(StateHashes() != before);
    BOOST_CHECK(OConsensus::g_brightid_db->ReadBlockJournal(block->GetHash()).has_value());

    BlockValidationState state;
    CBlockIndex* tip{WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip())};
    BOOST_REQUIRE_MESSAGE(m_node.chainman->ActiveChainstate().InvalidateBlock(state, tip), state.ToString());
    BOOST_CHECK_EQUAL(Height(), 101);
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value());
    BOOST_CHECK(StateHashes() == before);
}

// The journal itself: a block that changes records that already existed (a
// user verified again with another address, a measurement that gains a
// validator) and adds new ones. Undo puts every earlier value back. Opening
// the same block twice (connected again after an unclean stop) must not
// replace the values noted the first time.
BOOST_AUTO_TEST_CASE(journal_restores_earlier_values_and_survives_a_second_connect)
{
    const uint256 block_hash{uint256{42}};
    const uint256 existing_measurement{uint256{7}};
    const uint256 new_measurement{uint256{8}};
    const uint256 new_rate{uint256{9}};
    const std::string new_user_key{"state_on_accept_new_user"};
    const CPubKey other_key{GenerateRandomKey().GetPubKey()};
    const CPubKey new_user_address{GenerateRandomKey().GetPubKey()};

    OMeasurement::WaterPriceMeasurement m0{};
    m0.measurement_id = existing_measurement;
    m0.currency_code = "USD";
    m0.price = 150;
    m0.timestamp = 1700000000;
    BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(existing_measurement, m0));
    const auto before{StateHashes()};

    for (int pass = 0; pass < 2; ++pass) {
        OConsensus::OJournalBegin(block_hash);
        // existing user: record changed and linked to another address
        OConsensus::OJournalUser(USER_KEY);
        auto user{*OConsensus::g_brightid_db->ReadUser(USER_KEY)};
        user.trust_score = 0.5;
        BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(USER_KEY, user));
        BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(USER_KEY, HexStr(other_key)));
        // new user
        OConsensus::OJournalUser(new_user_key);
        VerifiedUser fresh;
        fresh.brightid_address = new_user_key;
        fresh.status = BrightIDStatus::VERIFIED;
        fresh.is_active = true;
        BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(new_user_key, fresh));
        BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(new_user_key, HexStr(new_user_address)));
        // existing measurement changed twice in the block, new measurement, new rate, new invite
        for (int change = 0; change < 2; ++change) {
            OConsensus::OJournalWaterPrice(existing_measurement);
            auto m{*OMeasurement::g_measurement_db->ReadWaterPrice(existing_measurement)};
            m.validators.push_back(other_key);
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(existing_measurement, m));
        }
        OConsensus::OJournalWaterPrice(new_measurement);
        OMeasurement::WaterPriceMeasurement m1{m0};
        m1.measurement_id = new_measurement;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(new_measurement, m1));
        OConsensus::OJournalExchangeRate(new_rate);
        OMeasurement::ExchangeRateMeasurement rate{};
        rate.measurement_id = new_rate;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteExchangeRate(new_rate, rate));
        OConsensus::OJournalInvite(new_rate);
        OMeasurement::MeasurementInvite invite{};
        invite.invite_id = new_rate;
        BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteInvite(new_rate, invite));
        OConsensus::OJournalEnd();
    }
    BOOST_CHECK(StateHashes() != before);

    // Outside an open journal nothing is recorded.
    OConsensus::OJournalInvite(uint256{99});
    BOOST_REQUIRE(OConsensus::UndoOBlockState(block_hash));
    BOOST_CHECK(StateHashes() == before);
    BOOST_CHECK(!OConsensus::g_brightid_db->ReadBlockJournal(block_hash).has_value());
    // A block without a journal is left alone.
    BOOST_CHECK(OConsensus::UndoOBlockState(uint256{43}));
    BOOST_CHECK(StateHashes() == before);
}

// ---------------------------------------------------------------------------
// A failure to store or to undo a block's O state (review of 13 December 2026).
//
// Before: when the records a block wrote could not be put back, the node wrote
// a line in its log, removed the block's coins and went on, with identity and
// measurement databases that no longer matched its chain. Part of the records
// could be put back and part not. A database that cannot write throws: thrown
// while a block was being connected, that left the block's coins applied and
// the block not connected, and for a block received from a peer the node
// caught it, logged it at debug level and went on.
// ---------------------------------------------------------------------------

// The journal of the tip cannot be read: the block stays, nothing is changed,
// the node stops. Once the journal is readable again the block is removed and
// everything it wrote is put back.
BOOST_AUTO_TEST_CASE(a_block_whose_o_state_cannot_be_undone_stays_and_the_node_stops)
{
    const uint256 invite_id{uint256{21}};
    const auto before{StateHashes()};
    const auto block{NewBlock({InviteTx(invite_id)})};
    BOOST_REQUIRE(Submit(block));
    BOOST_REQUIRE_EQUAL(Height(), 102);
    BOOST_REQUIRE(OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value());
    const auto journal{OConsensus::g_brightid_db->ReadBlockJournal(block->GetHash())};
    BOOST_REQUIRE(journal.has_value());

    // The journal with its last byte missing: the entry is there, cut short.
    std::vector<unsigned char> cut{*journal};
    BOOST_REQUIRE(!cut.empty());
    cut.pop_back();
    BOOST_REQUIRE(OConsensus::g_brightid_db->WriteBlockJournal(block->GetHash(), cut));
    const auto with_block{StateHashes()};
    BOOST_CHECK_EQUAL(m_node.exit_status.load(), EXIT_SUCCESS);

    CBlockIndex* tip{WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip())};
    {
        BlockValidationState state;
        BOOST_CHECK(!m_node.chainman->ActiveChainstate().InvalidateBlock(state, tip));
        BOOST_CHECK(state.IsError());
    }
    BOOST_CHECK_EQUAL(Height(), 102); // the block stays
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value());
    BOOST_CHECK(StateHashes() == with_block);
    {
        LOCK(m_node.chainman->GetMutex());
        BOOST_CHECK(m_node.chainman->ActiveChainstate().CoinsTip().GetBestBlock() == block->GetHash()); // its coins too
    }
    BOOST_CHECK_EQUAL(m_node.exit_status.load(), EXIT_FAILURE); // the node was told to stop

    // The same node once the journal can be read: the block is removed.
    BOOST_REQUIRE(OConsensus::g_brightid_db->WriteBlockJournal(block->GetHash(), *journal));
    m_node.exit_status.store(EXIT_SUCCESS);
    BOOST_CHECK(m_node.shutdown_signal->reset());
    {
        BlockValidationState state;
        BOOST_CHECK_MESSAGE(m_node.chainman->ActiveChainstate().InvalidateBlock(state, tip), state.ToString());
    }
    BOOST_CHECK_EQUAL(Height(), 101);
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(invite_id).has_value());
    BOOST_CHECK(StateHashes() == before);
}

// An undo that cannot finish changes nothing. The block changed a user and
// wrote a measurement; the measurement database is away. Before: the user was
// put back and the measurement stayed, a state that never existed.
BOOST_AUTO_TEST_CASE(an_undo_that_cannot_finish_changes_nothing)
{
    const uint256 block_hash{uint256{77}};
    const uint256 measurement_id{uint256{78}};
    const auto before{StateHashes()};

    OConsensus::OJournalBegin(block_hash);
    OConsensus::OJournalUser(USER_KEY);
    auto user{*OConsensus::g_brightid_db->ReadUser(USER_KEY)};
    const double trust_before{user.trust_score};
    user.trust_score = trust_before + 0.25;
    BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(USER_KEY, user));
    const CPubKey other_key{GenerateRandomKey().GetPubKey()}; // and linked to another address
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(USER_KEY, HexStr(other_key)));
    // a user the block created: putting it back means erasing it
    const std::string new_user_key{"state_on_accept_created_user"};
    OConsensus::OJournalUser(new_user_key);
    VerifiedUser created;
    created.brightid_address = new_user_key;
    created.status = BrightIDStatus::VERIFIED;
    created.is_active = true;
    BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(new_user_key, created));
    OConsensus::OJournalWaterPrice(measurement_id);
    OMeasurement::WaterPriceMeasurement m{};
    m.measurement_id = measurement_id;
    m.currency_code = "USD";
    m.price = 150;
    m.timestamp = 1700000000;
    BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(measurement_id, m));
    OConsensus::OJournalEnd();
    const auto applied{StateHashes()};
    BOOST_REQUIRE(applied != before);
    BOOST_REQUIRE(OConsensus::g_brightid_db->GetOAddress(USER_KEY) == HexStr(other_key));

    auto away{std::move(OMeasurement::g_measurement_db)};
    BOOST_REQUIRE(!OMeasurement::g_measurement_db);
    BOOST_CHECK(!OConsensus::UndoOBlockState(block_hash));
    BOOST_CHECK_EQUAL(OConsensus::g_brightid_db->ReadUser(USER_KEY)->trust_score, trust_before + 0.25); // not put back alone
    BOOST_CHECK(OConsensus::g_brightid_db->ReadUser(new_user_key).has_value());                         // not erased alone
    BOOST_CHECK(OConsensus::g_brightid_db->GetOAddress(USER_KEY) == HexStr(other_key));                 // the block's link still there
    BOOST_CHECK(OConsensus::g_brightid_db->GetStateHash() == applied.first);
    BOOST_CHECK(OConsensus::g_brightid_db->ReadBlockJournal(block_hash).has_value()); // the journal is kept
    OMeasurement::g_measurement_db = std::move(away);
    BOOST_CHECK(StateHashes() == applied);

    // With the database back, the same undo puts everything back.
    BOOST_CHECK(OConsensus::UndoOBlockState(block_hash));
    BOOST_CHECK_EQUAL(OConsensus::g_brightid_db->ReadUser(USER_KEY)->trust_score, trust_before);
    BOOST_CHECK(!OConsensus::g_brightid_db->ReadUser(new_user_key).has_value());
    BOOST_CHECK(OConsensus::g_brightid_db->GetOAddress(USER_KEY) == HexStr(m_user));
    BOOST_CHECK(StateHashes() == before);
    BOOST_CHECK(!OConsensus::g_brightid_db->ReadBlockJournal(block_hash).has_value());
}

// The database fails while a block's records are being written (here: on the
// journal of the block's second invitation, the first one already written).
// The block is not connected, its coins are not applied, the first invitation
// is put back, the node stops, and no exception leaves block processing. The
// same block is connected normally afterwards.
BOOST_AUTO_TEST_CASE(a_block_whose_o_state_cannot_be_stored_is_not_connected_and_the_node_stops)
{
    const uint256 first_id{uint256{31}}, second_id{uint256{32}};
    const CMutableTransaction first{InviteTx(first_id)};
    CMutableTransaction second{InviteTx(second_id)};
    second.vin[0].prevout = COutPoint{first.GetHash(), 1};
    second.vout[1].nValue -= 10000;
    const auto block{NewBlock({first, second})};
    const auto before{StateHashes()};

    // Stores of a block: the empty journal when it opens, then one per record.
    OConsensus::OJournalFailStoreForTesting(3);
    bool connected{true};
    BOOST_REQUIRE_NO_THROW(connected = Submit(block));
    OConsensus::OJournalFailStoreForTesting(0);
    BOOST_CHECK(!connected);
    BOOST_CHECK_EQUAL(Height(), 101);
    {
        LOCK(m_node.chainman->GetMutex());
        const uint256 tip{m_node.chainman->ActiveChain().Tip()->GetBlockHash()};
        BOOST_CHECK(m_node.chainman->ActiveChainstate().CoinsTip().GetBestBlock() == tip); // the coins are those of the tip
    }
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(first_id).has_value()); // written, then put back
    BOOST_CHECK(!OMeasurement::g_measurement_db->ReadInvite(second_id).has_value());
    BOOST_CHECK(!OConsensus::g_brightid_db->ReadBlockJournal(block->GetHash()).has_value());
    BOOST_CHECK(StateHashes() == before);
    BOOST_CHECK_EQUAL(m_node.exit_status.load(), EXIT_FAILURE);

    // The same node once the database writes again.
    m_node.exit_status.store(EXIT_SUCCESS);
    BOOST_CHECK(m_node.shutdown_signal->reset());
    BOOST_CHECK(Submit(block));
    BOOST_CHECK_EQUAL(Height(), 102);
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(first_id).has_value());
    BOOST_CHECK(OMeasurement::g_measurement_db->ReadInvite(second_id).has_value());
    BOOST_CHECK_EQUAL(m_node.exit_status.load(), EXIT_SUCCESS);
}

BOOST_AUTO_TEST_SUITE_END()
