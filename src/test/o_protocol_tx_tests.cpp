// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// Tests for issue #16: the payments the protocol itself creates (stabilization
// mint today; measurement rewards and invitations are built the same way) must
// travel in a block that the node's own rules accept and can undo.
//
// These cases describe the behaviour wanted and say nothing about HOW the
// payment is carried (extra coinbase outputs, or a transaction of its own):
// they only look at what the miner produces and at what the chain accepts.
// They FAIL on the code as it stands. Each case names the reason it fails for.
//
// The stability state is set through StabilizationMining::UpdateStabilityStatus
// and the users are written to an in-memory identity database: no RPC command
// is involved.

#include <chain.h>
#include <chainparams.h>
#include <consensus/brightid_integration.h>
#include <consensus/merkle.h>
#include <consensus/o_brightid_db.h>
#include <consensus/stabilization_consensus.h>
#include <consensus/stabilization_mining.h>
#include <consensus/tx_check.h>
#include <consensus/validation.h>
#include <addresstype.h>
#include <key.h>
#include <node/miner.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <util/strencodings.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

const std::string UNSTABLE_CURRENCY{"OEUR"};
const std::string STABLE_CURRENCY{"OUSD"};
constexpr int USER_COUNT{3};

//! Regtest chain at genesis, three verified users born in a stable currency,
//! one other currency unstable for longer than the confirmation range: the
//! protocol owes a stabilization mint in the very next block.
struct MintDueSetup : public RegTestingSetup {
    std::unique_ptr<OConsensus::CIdentityUserDB> m_previous_db;
    std::vector<CPubKey> m_users;

    MintDueSetup()
    {
        m_previous_db = std::move(OConsensus::g_brightid_db);
        OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        for (int i = 0; i < USER_COUNT; ++i) {
            const CKey key{GenerateRandomKey()};
            const CPubKey pubkey{key.GetPubKey()};
            const std::string provider_address{"protocol_tx_test_user_" + std::to_string(i)};
            VerifiedUser user;
            user.brightid_address = provider_address;
            user.context_id = "USA:" + STABLE_CURRENCY;
            user.status = BrightIDStatus::VERIFIED;
            user.verification_timestamp = 1700000000;
            user.expiration_timestamp = 4000000000;
            user.is_active = true;
            BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(provider_address, user));
            BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(provider_address, HexStr(pubkey)));
            m_users.push_back(pubkey);
        }
        // Stable: expected price == observed price. Unstable: 50% apart, and
        // since a height far enough in the past for the mint to be due at height 1.
        OConsensus::g_stabilization_mining.UpdateStabilityStatus(STABLE_CURRENCY, 1.0, 1.0, 1.0, 0);
        OConsensus::g_stabilization_mining.UpdateStabilityStatus(UNSTABLE_CURRENCY, 1.0, 1.5, 1.0,
                                                                 -2 * OConsensus::StabilizationConfig::UNSTABLE_TIME_RANGE);
    }

    ~MintDueSetup()
    {
        // The stability map has no reset: put the currency back to stable.
        OConsensus::g_stabilization_mining.UpdateStabilityStatus(UNSTABLE_CURRENCY, 1.0, 1.0, 1.0, 0);
        OConsensus::g_brightid_db = std::move(m_previous_db);
    }

    //! A block holding only a coinbase, as the miner has it when it asks for the mint.
    CBlock CoinbaseOnlyBlock(int height) const
    {
        CMutableTransaction coinbase;
        coinbase.vin.resize(1);
        coinbase.vin[0].prevout.SetNull();
        coinbase.vin[0].scriptSig = CScript() << height << OP_0;
        coinbase.vout.emplace_back(GetBlockSubsidy(height, Params().GetConsensus()), CScript() << OP_TRUE);
        CBlock block;
        block.vtx.push_back(MakeTransactionRef(std::move(coinbase)));
        return block;
    }

    //! How many outputs of the block pay this script.
    static int OutputsPaying(const CBlock& block, const CScript& script)
    {
        int n{0};
        for (const auto& tx : block.vtx) {
            for (const auto& out : tx->vout) {
                if (out.scriptPubKey == script && out.nValue > 0) ++n;
            }
        }
        return n;
    }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_protocol_tx_tests, MintDueSetup)

// The setup itself: a mint is due and it pays the three users. Passes today.
BOOST_AUTO_TEST_CASE(setup_makes_a_mint_due)
{
    const CBlock block{CoinbaseOnlyBlock(1)};
    BOOST_REQUIRE(OConsensus::ShouldTriggerStabilization(block, 1));
    const auto mint{OConsensus::g_stabilization_mining.CreateStabilizationTransactions(block, 1)};
    BOOST_REQUIRE_EQUAL(mint.size(), 1U);
    BOOST_CHECK_EQUAL(mint[0].vout.size(), static_cast<size_t>(USER_COUNT));
    for (const auto& out : mint[0].vout) {
        BOOST_CHECK(out.nValue >= OConsensus::StabilizationConfig::MIN_STABILIZATION_REWARD);
        BOOST_CHECK(out.nValue <= OConsensus::StabilizationConfig::MAX_STABILIZATION_REWARD);
    }
}

// Whatever the protocol hands the miner as a transaction of its own must pass
// the base transaction check.
// Fails today: no input, CheckTransaction answers bad-txns-vin-empty.
BOOST_AUTO_TEST_CASE(protocol_transactions_pass_the_base_check)
{
    const CBlock block{CoinbaseOnlyBlock(1)};
    const auto mint{OConsensus::g_stabilization_mining.CreateStabilizationTransactions(block, 1)};
    BOOST_REQUIRE(!mint.empty());
    for (const auto& tx : mint) {
        TxValidationState state;
        const bool ok{CheckTransaction(tx, state)};
        BOOST_CHECK_MESSAGE(ok, "CheckTransaction refuses the stabilization transaction: " + state.ToString());
    }
}

// With a mint due, the miner must still be able to build a block that its own
// validity test accepts.
// Fails today: CreateNewBlock throws "TestBlockValidity failed".
BOOST_AUTO_TEST_CASE(miner_builds_a_valid_block_when_a_mint_is_due)
{
    node::BlockAssembler::Options options;
    options.coinbase_output_script = CScript() << OP_TRUE;
    std::string error;
    std::unique_ptr<node::CBlockTemplate> block_template;
    try {
        block_template = node::BlockAssembler{m_node.chainman->ActiveChainstate(), m_node.mempool.get(), options}.CreateNewBlock();
    } catch (const std::exception& e) {
        error = e.what();
    }
    BOOST_REQUIRE_MESSAGE(block_template != nullptr, "the miner cannot build a block while a mint is due: " + error);
    for (const CPubKey& user : m_users) {
        BOOST_CHECK_EQUAL(OutputsPaying(block_template->block, GetScriptForDestination(PKHash(user))), 1);
    }
}

// The block with the mint is accepted, pays each user once, and can be removed
// again (a reorganisation must be able to go back past a mint).
// Fails today at the first step, for the reason of the case above.
BOOST_AUTO_TEST_CASE(block_with_a_mint_connects_and_disconnects)
{
    node::BlockAssembler::Options options;
    options.coinbase_output_script = CScript() << OP_TRUE;
    std::string error;
    std::shared_ptr<CBlock> block;
    try {
        block = std::make_shared<CBlock>(
            node::BlockAssembler{m_node.chainman->ActiveChainstate(), m_node.mempool.get(), options}.CreateNewBlock()->block);
    } catch (const std::exception& e) {
        error = e.what();
    }
    BOOST_REQUIRE_MESSAGE(block != nullptr, "no block to connect: " + error);

    block->hashMerkleRoot = BlockMerkleRoot(*block);
    while (!CheckProofOfWork(block->GetHash(), block->nBits, Params().GetConsensus())) ++block->nNonce;

    bool new_block{false};
    BOOST_REQUIRE(m_node.chainman->ProcessNewBlock(block, /*force_processing=*/true, /*min_pow_checked=*/true, &new_block));
    BOOST_REQUIRE_EQUAL(WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveHeight()), 1);
    for (const CPubKey& user : m_users) {
        BOOST_CHECK_EQUAL(OutputsPaying(*block, GetScriptForDestination(PKHash(user))), 1);
    }

    BlockValidationState state;
    CBlockIndex* tip{WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveChain().Tip())};
    BOOST_REQUIRE_MESSAGE(m_node.chainman->ActiveChainstate().InvalidateBlock(state, tip),
                          "the block with the mint cannot be removed: " + state.ToString());
    BOOST_CHECK_EQUAL(WITH_LOCK(m_node.chainman->GetMutex(), return m_node.chainman->ActiveHeight()), 0);
}

// The stabilization validator must recognise, in a block, the mint it asked
// for. The block here is the one the miner assembles today (coinbase, then the
// protocol's transaction).
// Fails today: the validator finds stabilization transactions through a map
// (StabilizationCoinsManager::m_stabilization_txs) that no code ever fills, so
// it counts none and answers bad-stabilization-missing.
BOOST_AUTO_TEST_CASE(validator_recognises_the_mint_it_asked_for)
{
    CBlock block{CoinbaseOnlyBlock(1)};
    const auto mint{OConsensus::g_stabilization_mining.CreateStabilizationTransactions(block, 1)};
    BOOST_REQUIRE(!mint.empty());
    for (const auto& tx : mint) block.vtx.push_back(MakeTransactionRef(tx));

    BlockValidationState state;
    const bool ok{OConsensus::g_stabilization_consensus_validator.ValidateStabilizationTransactions(block, 1, state)};
    BOOST_CHECK_MESSAGE(ok, "the validator refuses the block that carries the mint: " + state.ToString());
}

// A node that receives the block recomputes the mint and compares it with the
// one in the block (StabilizationConsensusValidator::CheckStabilizationConsensusRules),
// so the same block and the same state must always give the same mint.
// Fails today: the recipients are shuffled with a random source that has no
// seed (StabilizationMining::RandomSample), so the order of the outputs, and
// with more users than places the recipients themselves, change at each call.
// This is the subject of issue #3; it is here because no way of carrying the
// mint can make a block valid on a second node while it holds.
BOOST_AUTO_TEST_CASE(the_same_block_gives_the_same_mint_each_time)
{
    const CBlock block{CoinbaseOnlyBlock(1)};
    std::set<Txid> seen;
    for (int i = 0; i < 40; ++i) {
        const auto mint{OConsensus::g_stabilization_mining.CreateStabilizationTransactions(block, 1)};
        BOOST_REQUIRE_EQUAL(mint.size(), 1U);
        seen.insert(mint[0].GetHash());
    }
    BOOST_CHECK_MESSAGE(seen.size() == 1, "40 computations of the same mint gave " + std::to_string(seen.size()) + " different transactions");
}

BOOST_AUTO_TEST_SUITE_END()
