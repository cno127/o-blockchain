// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// The recipients of a stabilization mint are drawn among the verified users.
// Every node must draw the same ones, or the mint one node builds is not the
// mint another node expects (issue #3). The draw is therefore seeded from
// consensus data (previous block hash, currency, height) and starts from a
// sorted list of candidates. These cases hold that property:
//  - the same seed gives the same recipients, call after call;
//  - the order in which the identity database hands the candidates over does
//    not matter;
//  - another seed gives another draw (the seed is really used);
//  - the same block gives the same mint transaction each time.
//
// Not covered here: UserRegistryConsensus::SelectRandomEndorsers got the same
// treatment in the same change, but it is private and nothing calls it.

#include <chainparams.h>
#include <consensus/brightid_integration.h>
#include <consensus/o_brightid_db.h>
#include <consensus/stabilization_mining.h>
#include <consensus/validation.h>
#include <key.h>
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
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

const std::string UNSTABLE_CURRENCY{"OEUR"};
const std::string STABLE_CURRENCY{"OUSD"};
constexpr int USER_COUNT{12};
constexpr int DRAWN{5};

//! Regtest chain at genesis and an in-memory identity database with twelve
//! verified users born in a stable currency. Their keys are fixed, so a run
//! can be repeated.
struct DrawSetup : public RegTestingSetup {
    std::unique_ptr<OConsensus::CIdentityUserDB> m_previous_db;

    DrawSetup()
    {
        m_previous_db = std::move(OConsensus::g_brightid_db);
        FillDatabase(/*reversed=*/false);
    }

    ~DrawSetup()
    {
        // The stability map has no reset: put the currency back to stable.
        OConsensus::g_stabilization_mining.UpdateStabilityStatus(UNSTABLE_CURRENCY, 1.0, 1.0, 1.0, /*block_time=*/0, 0);
        OConsensus::g_brightid_db = std::move(m_previous_db);
    }

    static CPubKey UserKey(int i)
    {
        std::vector<unsigned char> secret(32, 0);
        secret[0] = 0x51;
        secret[31] = static_cast<unsigned char>(i + 1);
        CKey key;
        key.Set(secret.begin(), secret.end(), /*fCompressedIn=*/true);
        return key.GetPubKey();
    }

    //! A fresh database with the same twelve users. The database lists users by
    //! their provider address; `reversed` gives the addresses out in the
    //! opposite order, so the same users come back in another order.
    void FillDatabase(bool reversed)
    {
        OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        for (int i = 0; i < USER_COUNT; ++i) {
            const int rank{reversed ? USER_COUNT - 1 - i : i};
            const std::string provider_address{"seeded_draw_test_user_" + std::string(1, static_cast<char>('a' + rank))};
            VerifiedUser user;
            user.brightid_address = provider_address;
            user.context_id = "USA:" + STABLE_CURRENCY;
            user.status = BrightIDStatus::VERIFIED;
            user.verification_timestamp = 1700000000;
            user.expiration_timestamp = 4000000000;
            user.is_active = true;
            BOOST_REQUIRE(OConsensus::g_brightid_db->WriteUser(provider_address, user));
            BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(provider_address, HexStr(UserKey(i))));
        }
    }

    static uint256 Seed(unsigned char n)
    {
        uint256 seed;
        *seed.begin() = n;
        *(seed.begin() + 31) = 0x5d;
        return seed;
    }

    static std::vector<CPubKey> Draw(const uint256& seed)
    {
        return OConsensus::g_stabilization_mining.SelectRecipientsFromCurrency(DRAWN, STABLE_CURRENCY, seed);
    }

    //! A block holding only a coinbase, as the miner has it when it asks for the mint.
    static CBlock CoinbaseOnlyBlock(int height, unsigned char prev)
    {
        CMutableTransaction coinbase;
        coinbase.vin.resize(1);
        coinbase.vin[0].prevout.SetNull();
        coinbase.vin[0].scriptSig = CScript() << height << OP_0;
        coinbase.vout.emplace_back(GetBlockSubsidy(height, Params().GetConsensus()), CScript() << OP_TRUE);
        CBlock block;
        block.hashPrevBlock = Seed(prev);
        block.vtx.push_back(MakeTransactionRef(std::move(coinbase)));
        return block;
    }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_seeded_draw_tests, DrawSetup)

BOOST_AUTO_TEST_CASE(the_same_seed_gives_the_same_recipients)
{
    const std::vector<CPubKey> first{Draw(Seed(1))};
    BOOST_REQUIRE_EQUAL(first.size(), static_cast<size_t>(DRAWN));
    BOOST_CHECK_EQUAL(std::set<CPubKey>(first.begin(), first.end()).size(), static_cast<size_t>(DRAWN)); // five different users
    int different{0};
    for (int i = 0; i < 40; ++i) {
        if (Draw(Seed(1)) != first) ++different;
    }
    BOOST_CHECK_MESSAGE(different == 0, std::to_string(different) + " of 40 draws with the same seed differ from the first");
}

BOOST_AUTO_TEST_CASE(the_order_of_the_candidates_does_not_matter)
{
    const std::vector<CPubKey> listed{OConsensus::g_brightid_db->FindUsersByBirthCurrency(STABLE_CURRENCY)};
    BOOST_REQUIRE_EQUAL(listed.size(), static_cast<size_t>(USER_COUNT));
    std::vector<std::vector<CPubKey>> draws;
    for (unsigned char s = 1; s <= 8; ++s) draws.push_back(Draw(Seed(s)));

    FillDatabase(/*reversed=*/true);
    const std::vector<CPubKey> listed_reversed{OConsensus::g_brightid_db->FindUsersByBirthCurrency(STABLE_CURRENCY)};
    BOOST_REQUIRE_EQUAL(listed_reversed.size(), static_cast<size_t>(USER_COUNT));
    BOOST_REQUIRE(listed_reversed != listed); // the database really hands the same users over in another order
    BOOST_CHECK(std::set<CPubKey>(listed.begin(), listed.end()) == std::set<CPubKey>(listed_reversed.begin(), listed_reversed.end()));
    for (unsigned char s = 1; s <= 8; ++s) {
        BOOST_CHECK_MESSAGE(Draw(Seed(s)) == draws[s - 1], "seed " + std::to_string(s) + ": the draw changed with the order of the candidates");
    }
}

BOOST_AUTO_TEST_CASE(another_seed_gives_another_draw)
{
    std::set<std::vector<CPubKey>> seen;
    for (unsigned char s = 1; s <= 8; ++s) seen.insert(Draw(Seed(s)));
    // 95,040 ordered draws of 5 among 12: eight seeds landing on fewer than six different ones would mean the seed is not used.
    BOOST_CHECK_MESSAGE(seen.size() >= 6, "8 seeds gave only " + std::to_string(seen.size()) + " different draws");
}

BOOST_AUTO_TEST_CASE(the_same_block_gives_the_same_mint_each_time)
{
    // One currency stable, one unstable for longer than the confirmation range: a mint is due at height 1.
    OConsensus::g_stabilization_mining.UpdateStabilityStatus(STABLE_CURRENCY, 1.0, 1.0, 1.0, /*block_time=*/0, 0);
    OConsensus::g_stabilization_mining.UpdateStabilityStatus(UNSTABLE_CURRENCY, 1.0, 1.5, 1.0, /*block_time=*/1, 0);
    OConsensus::g_stabilization_mining.UpdateStabilityStatus(UNSTABLE_CURRENCY, 1.0, 1.5, 1.0, /*block_time=*/1 + 2 * OConsensus::StabilizationConfig::UNSTABLE_SECONDS, 0);
    const CBlock block{CoinbaseOnlyBlock(1, 7)};
    std::set<std::vector<Txid>> seen;
    for (int i = 0; i < 40; ++i) {
        const auto mint{OConsensus::g_stabilization_mining.CreateStabilizationTransactions(block, 1)};
        BOOST_REQUIRE(!mint.empty());
        std::vector<Txid> ids;
        for (const auto& tx : mint) ids.push_back(tx.GetHash());
        seen.insert(ids);
    }
    BOOST_CHECK_MESSAGE(seen.size() == 1, "40 computations of the same mint gave " + std::to_string(seen.size()) + " different results");

    // The same again once the database lists the users in another order.
    FillDatabase(/*reversed=*/true);
    const auto mint{OConsensus::g_stabilization_mining.CreateStabilizationTransactions(block, 1)};
    std::vector<Txid> ids;
    for (const auto& tx : mint) ids.push_back(tx.GetHash());
    BOOST_CHECK(seen.count(ids) == 1);
}

// Decided 12 December 2026: the mint pays the formula. What the transactions
// pay out is the amount the formula gives: no minimum and no maximum per
// recipient, and nothing lost when the amount does not divide evenly.
BOOST_AUTO_TEST_CASE(the_mint_pays_exactly_the_formula)
{
    OConsensus::g_stabilization_mining.UpdateStabilityStatus(STABLE_CURRENCY, 1.0, 1.0, 1.0, /*block_time=*/0, 0);
    OConsensus::g_stabilization_mining.UpdateStabilityStatus(UNSTABLE_CURRENCY, 1.0, 1.5, 1.0, /*block_time=*/1, 0);
    OConsensus::g_stabilization_mining.UpdateStabilityStatus(UNSTABLE_CURRENCY, 1.0, 1.5, 1.0, /*block_time=*/1 + 2 * OConsensus::StabilizationConfig::UNSTABLE_SECONDS, 0);
    // A large mint (far more than 100 O each), an uneven one, and a tiny one
    // (fewer units than recipients).
    for (const CAmount value : {CAmount{400'000'060}, CAmount{2'000'140}, CAmount{140}}) {
        CBlock block{CoinbaseOnlyBlock(1, 7)};
        CMutableTransaction coinbase{*block.vtx[0]};
        coinbase.vout[0].nValue = value;
        block.vtx[0] = MakeTransactionRef(std::move(coinbase));

        const CAmount due{OConsensus::g_stabilization_mining.CalculateCoinsForCurrency(UNSTABLE_CURRENCY, block, 1)};
        BOOST_REQUIRE(due > 0);
        const auto mint{OConsensus::g_stabilization_mining.CreateStabilizationTransactions(block, 1)};
        BOOST_REQUIRE_EQUAL(mint.size(), 1U);
        CAmount paid{0};
        CAmount smallest{mint[0].vout.at(0).nValue}, largest{0};
        for (const auto& out : mint[0].vout) {
            BOOST_CHECK(out.nValue > 0);
            paid += out.nValue;
            smallest = std::min(smallest, out.nValue);
            largest = std::max(largest, out.nValue);
        }
        BOOST_CHECK_MESSAGE(paid == due, "block value " + std::to_string(value) + ": the formula gives " + std::to_string(due) +
                                         ", the transaction pays " + std::to_string(paid));
        BOOST_CHECK(largest - smallest <= 1); // equal shares, the remainder one unit at a time
    }
}

BOOST_AUTO_TEST_SUITE_END()
