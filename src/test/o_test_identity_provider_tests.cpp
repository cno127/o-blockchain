// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Issue #55: no user could be verified on a test network, because no identity
// provider existed there (the list of the chain parameters is empty on every
// chain) and nothing could add one.
//
// Decided 12 December 2026: on test networks only, the node accepts identity
// provider keys given at start-up, and the operator of the test network signs
// the verifications. The main network refuses the option.
//
// The approval used here was signed OUTSIDE the node, by the python code a
// test network operator uses (o_test_identity_provider_vectors.h says how).

#include <consensus/brightid_integration.h>
#include <consensus/identity_provider_registry.h>
#include <consensus/o_block_undo.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_tx_validation.h>
#include <consensus/params.h>
#include <key.h>
#include <measurement/o_measurement_db.h>
#include <primitives/o_key.h>
#include <primitives/o_sign.h>
#include <primitives/block.h>
#include <primitives/o_transactions.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <test/o_test_identity_provider_vectors.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {

using OConsensus::ParseTestIdentityProviders;
using Providers = std::vector<Consensus::OLaunchIdentityProvider>;

std::string Option(const std::string& id = O_TESTIDP_ID, const std::string& key = O_TESTIDP_PROVIDER_KEY) { return id + ":" + key; }

CKey UserKey()
{
    std::vector<unsigned char> secret(32, O_TESTIDP_USER_SECRET_BYTE);
    CKey key;
    key.Set(secret.begin(), secret.end(), /*fCompressedIn=*/true);
    return key;
}

//! The verification of the fixture, with the user's own signature added (made here, by the user's key).
OTransactions::CUserVerificationData Verification()
{
    OTransactions::CUserVerificationData data;
    data.user_id = O_TESTIDP_USER_ID;
    data.identity_provider = O_TESTIDP_ID;
    data.country_code = O_TESTIDP_COUNTRY;
    data.birth_currency = O_TESTIDP_CURRENCY;
    data.verification_data = O_TESTIDP_DATA;
    data.timestamp = O_TESTIDP_TIMESTAMP;
    data.expiration = O_TESTIDP_EXPIRATION;
    data.o_pubkey = UserKey().GetPubKey();
    data.provider_sig = ParseHex(O_TESTIDP_PROVIDER_SIG);
    BOOST_REQUIRE(OTransactions::SignOMessageHash(UserKey(), data.GetHash(), data.user_sig));
    return data;
}

//! The global list of providers as a test network node holds it after start-up; emptied again at the end.
struct TestNetworkProviders {
    bool loaded{false};
    explicit TestNetworkProviders(const std::vector<std::string>& options, bool test_chain = true)
    {
        Providers providers;
        std::string error;
        if (!ParseTestIdentityProviders(options, test_chain, providers, error)) return;
        loaded = OConsensus::g_identity_provider_registry.LoadLaunchProviders(providers);
    }
    ~TestNetworkProviders() { OConsensus::g_identity_provider_registry.ClearForTest(); }
};

struct OTestIdpSetup : public BasicTestingSetup {
    std::unique_ptr<OConsensus::CIdentityUserDB> m_previous_identity_db;
    std::unique_ptr<OMeasurement::CMeasurementDB> m_previous_measurement_db;
    OTestIdpSetup()
    {
        m_previous_identity_db = std::move(OConsensus::g_brightid_db);
        m_previous_measurement_db = std::move(OMeasurement::g_measurement_db);
        OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        OMeasurement::g_measurement_db = std::make_unique<OMeasurement::CMeasurementDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
    }
    ~OTestIdpSetup()
    {
        OConsensus::g_brightid_db = std::move(m_previous_identity_db);
        OMeasurement::g_measurement_db = std::move(m_previous_measurement_db);
    }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_test_identity_provider_tests, OTestIdpSetup)

BOOST_AUTO_TEST_CASE(the_option_is_read_on_a_test_network)
{
    Providers providers;
    std::string error;
    BOOST_REQUIRE_MESSAGE(ParseTestIdentityProviders({Option()}, /*test_chain=*/true, providers, error), error);
    BOOST_REQUIRE_EQUAL(providers.size(), 1U);
    BOOST_CHECK_EQUAL(providers[0].id, O_TESTIDP_ID);
    BOOST_CHECK(providers[0].key == ParseHex(O_TESTIDP_PROVIDER_KEY));
    BOOST_CHECK_EQUAL(providers[0].key.size(), O_KEY_HYBRID_KEY_SIZE);

    // Given several times: several providers, added after those already in the list.
    BOOST_REQUIRE(ParseTestIdentityProviders({Option("second-one")}, true, providers, error));
    BOOST_REQUIRE_EQUAL(providers.size(), 2U);
    BOOST_CHECK_EQUAL(providers[1].id, "second-one");

    // Not given: nothing changes, on any network.
    Providers none;
    BOOST_CHECK(ParseTestIdentityProviders({}, true, none, error) && none.empty());
    BOOST_CHECK(ParseTestIdentityProviders({}, false, none, error) && none.empty());
}

BOOST_AUTO_TEST_CASE(the_main_network_refuses_the_option)
{
    Providers providers;
    std::string error;
    BOOST_CHECK(!ParseTestIdentityProviders({Option()}, /*test_chain=*/false, providers, error));
    BOOST_CHECK(providers.empty());
    BOOST_CHECK(error.find("test networks only") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(a_badly_written_option_is_refused)
{
    const std::string key{O_TESTIDP_PROVIDER_KEY};
    const auto refused = [](const std::vector<std::string>& values) {
        Providers providers;
        std::string error;
        const bool ok{ParseTestIdentityProviders(values, true, providers, error)};
        BOOST_CHECK(ok || (providers.empty() && !error.empty())); // refused: nothing added, a reason given
        return !ok;
    };
    BOOST_CHECK(!refused({Option()}));
    BOOST_CHECK(refused({key}));                                        // no id
    BOOST_CHECK(refused({":" + key}));                                  // empty id
    BOOST_CHECK(refused({Option(std::string(51, 'a'))}));               // id too long
    BOOST_CHECK(!refused({Option(std::string(50, 'a'))}));
    BOOST_CHECK(refused({Option("Test Operator")}));                    // capitals, a space
    BOOST_CHECK(refused({Option("testnet-operator", "")}));             // no key
    BOOST_CHECK(refused({Option("testnet-operator", "zz" + key.substr(2))}));   // not hexadecimal
    BOOST_CHECK(refused({Option("testnet-operator", key.substr(0, key.size() - 2))})); // one byte short
    BOOST_CHECK(refused({Option("testnet-operator", key + "00")}));     // one byte long
    BOOST_CHECK(refused({Option("testnet-operator", key.substr(0, 66))}));      // a plain secp256k1 key
    BOOST_CHECK(refused({Option("testnet-operator", "05" + key.substr(2))}));   // not a compressed key
    BOOST_CHECK(refused({Option(), Option()}));                         // the same id twice
    BOOST_CHECK(refused({Option(), Option("other", "")}));              // one bad value refuses the whole list
}

// The hash and the signature made outside the node are the ones the node computes and accepts.
BOOST_AUTO_TEST_CASE(an_approval_signed_outside_the_node_is_accepted)
{
    const auto data{Verification()};
    BOOST_CHECK_EQUAL(HexStr(UserKey().GetPubKey()), O_TESTIDP_USER_PUBKEY);
    const uint256 hash{data.GetHash()};
    BOOST_CHECK_EQUAL(HexStr(std::span<const unsigned char>{hash.begin(), hash.size()}), O_TESTIDP_HASH);
    BOOST_REQUIRE(data.IsValid());

    // A node started without the option (every network before this change): refused.
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(data));

    {
        const TestNetworkProviders started_with{{Option()}};
        BOOST_REQUIRE(started_with.loaded);
        BOOST_CHECK(OConsensus::ValidateProviderSignature(data));
        BOOST_CHECK(OConsensus::ValidateUserSignature(data));

        // The approval covers every field: change one and it no longer holds.
        const auto changed = [&](const std::function<void(OTransactions::CUserVerificationData&)>& change) {
            auto copy{data};
            change(copy);
            return OConsensus::ValidateProviderSignature(copy);
        };
        BOOST_CHECK(!changed([](auto& d) { d.user_id = "alice-0002"; }));
        BOOST_CHECK(!changed([](auto& d) { d.country_code = "USA"; }));
        BOOST_CHECK(!changed([](auto& d) { d.birth_currency = "OUSD"; }));
        BOOST_CHECK(!changed([](auto& d) { d.verification_data = "{}"; }));
        BOOST_CHECK(!changed([](auto& d) { d.timestamp += 1; }));
        BOOST_CHECK(!changed([](auto& d) { d.expiration += 1; }));
        BOOST_CHECK(!changed([](auto& d) { d.o_pubkey = GenerateRandomKey().GetPubKey(); })); // somebody else's key
        BOOST_CHECK(!changed([](auto& d) { d.identity_provider = "brightid"; }));
        BOOST_CHECK(!changed([](auto& d) { d.provider_sig[10] ^= 1; }));                       // the ECDSA part
        BOOST_CHECK(!changed([](auto& d) { d.provider_sig[d.provider_sig.size() - 10] ^= 1; })); // the ML-DSA part
    }

    // A provider taken off the list of accepted providers is refused, although its key is still known.
    {
        const TestNetworkProviders started_with{{Option()}};
        BOOST_REQUIRE(started_with.loaded);
        BOOST_REQUIRE(OConsensus::ValidateProviderSignature(data));
        BOOST_REQUIRE(OConsensus::g_identity_provider_registry.RemoveFromWhitelist(O_TESTIDP_ID));
        BOOST_CHECK(!OConsensus::ValidateProviderSignature(data));
    }

    // A node started with another key under the same name: refused.
    {
        std::string other_key{O_TESTIDP_PROVIDER_KEY};
        other_key[other_key.size() - 1] = other_key.back() == '0' ? '1' : '0';
        const TestNetworkProviders started_with{{Option(O_TESTIDP_ID, other_key)}};
        BOOST_REQUIRE(started_with.loaded);
        BOOST_CHECK(!OConsensus::ValidateProviderSignature(data));
    }
    // The main network: the option is refused, so nothing is loaded and the approval is refused.
    {
        const TestNetworkProviders started_with{{Option()}, /*test_chain=*/false};
        BOOST_CHECK(!started_with.loaded);
        BOOST_CHECK(!OConsensus::ValidateProviderSignature(data));
    }
}

// The whole step a block goes through: the user becomes a verified user, until the verification runs out.
BOOST_AUTO_TEST_CASE(the_user_becomes_a_verified_user)
{
    const auto data{Verification()};
    const CPubKey user{UserKey().GetPubKey()};
    const CTransaction tx{CMutableTransaction{}};
    const std::string user_key{std::string{O_TESTIDP_ID} + ":" + O_TESTIDP_USER_ID};

    // Without the provider: refused, nothing written.
    BOOST_CHECK(!OConsensus::ProcessUserVerification(data, tx, /*height=*/10, /*block_time=*/O_TESTIDP_TIMESTAMP + 600));
    BOOST_CHECK(!OConsensus::g_brightid_db->ReadUser(user_key).has_value());
    BOOST_CHECK(!OConsensus::IsMeasurerVerified(user, O_TESTIDP_TIMESTAMP + 600));

    const TestNetworkProviders started_with{{Option()}};
    BOOST_REQUIRE(started_with.loaded);
    BOOST_REQUIRE(OConsensus::ProcessUserVerification(data, tx, /*height=*/10, /*block_time=*/O_TESTIDP_TIMESTAMP + 600));
    const auto stored{OConsensus::g_brightid_db->ReadUser(user_key)};
    BOOST_REQUIRE(stored.has_value());
    BOOST_CHECK(stored->IsVerified());
    BOOST_CHECK_EQUAL(stored->context_id, std::string{O_TESTIDP_COUNTRY} + ":" + O_TESTIDP_CURRENCY);
    BOOST_CHECK_EQUAL(stored->expiration_timestamp, O_TESTIDP_EXPIRATION);
    BOOST_CHECK(OConsensus::IsMeasurerVerified(user, O_TESTIDP_TIMESTAMP + 600));
    BOOST_CHECK(OConsensus::IsMeasurerVerified(user, O_TESTIDP_EXPIRATION));
    BOOST_CHECK(!OConsensus::IsMeasurerVerified(user, O_TESTIDP_EXPIRATION + 1)); // run out
}

// The user a verification names is noted in the journal of the block, and the
// journal stored, before anything is written: writing the user then stores
// nothing more. Removing the block removes the user.
BOOST_AUTO_TEST_CASE(a_user_verification_is_noted_in_the_journal_before_anything_is_written)
{
    const auto data{Verification()};
    const TestNetworkProviders started_with{{Option()}};
    BOOST_REQUIRE(started_with.loaded);
    const std::string user_key{std::string{O_TESTIDP_ID} + ":" + O_TESTIDP_USER_ID};
    CMutableTransaction carrying;
    carrying.vin.emplace_back();
    carrying.vin[0].prevout.n = 0; // spends something: not a reward transaction
    carrying.vout.emplace_back(0, data.ToScript());
    CBlock block;
    block.vtx.push_back(MakeTransactionRef(carrying));
    const uint256 block_hash{uint256{91}};

    const int stores{OConsensus::OJournalStoresForTesting()};
    OConsensus::OJournalBegin(block_hash);
    OConsensus::OJournalNoteAhead();
    OConsensus::NoteOBlockRecords(block);
    OConsensus::OJournalStoreNoted();
    // Stored empty when it opened, then once with the user.
    BOOST_CHECK_MESSAGE(OConsensus::OJournalStoresForTesting() - stores == 2,
                        "the journal was stored " << OConsensus::OJournalStoresForTesting() - stores << " times before the user was written, not 2");
    BOOST_REQUIRE(OConsensus::ProcessUserVerification(data, *block.vtx[0], /*height=*/10, /*block_time=*/O_TESTIDP_TIMESTAMP + 600));
    BOOST_CHECK_MESSAGE(OConsensus::OJournalStoresForTesting() - stores == 2, "the journal was stored again when the user was written");
    OConsensus::OJournalEnd();

    BOOST_REQUIRE(OConsensus::g_brightid_db->ReadUser(user_key).has_value());
    BOOST_REQUIRE(OConsensus::UndoOBlockState(block_hash));
    BOOST_CHECK(!OConsensus::g_brightid_db->ReadUser(user_key).has_value());
}

BOOST_AUTO_TEST_SUITE_END()
