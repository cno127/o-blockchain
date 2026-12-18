// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// The rules of an identity that exists already (decided on 13, 15 and 17
// December 2026):
//   - its country and its birth currency are for life;
//   - a renewal is accepted while the verification still runs;
//   - the identity provider links a new key, at most once in 30 days, and the
//     old key stops counting;
//   - a key belongs to one identity, and a key an identity has left is never
//     accepted again, for any identity;
//   - a key linked by mistake is corrected: after a change of key the provider
//     may change it once more within 7 days, without waiting the 30;
//   - a verification is accepted only if the provider dated it later than the
//     one stored: an old one is public and could be sent again.
//
// Before: a verification was ignored while one was running, and once it had
// run out a new one overwrote country, birth currency and key with no check;
// the old key kept its link to the identity; a second identity could take a
// key that belonged to another (independent review of 13 December 2026).
//
// The approvals are signed OUTSIDE the node (o_identity_rules_vectors.h): the
// node checks a provider's signature and cannot make one.

#include <consensus/brightid_integration.h>
#include <consensus/identity_provider_registry.h>
#include <consensus/o_block_undo.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_tx_validation.h>
#include <consensus/params.h>
#include <key.h>
#include <measurement/o_measurement_db.h>
#include <primitives/block.h>
#include <primitives/o_key.h>
#include <primitives/o_sign.h>
#include <primitives/o_transactions.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <streams.h>
#include <test/o_identity_correction_vectors.h>
#include <test/o_identity_rules_vectors.h>
#include <test/o_test_identity_provider_vectors.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <memory>
#include <string>
#include <vector>

namespace {

constexpr int64_t DAY{24 * 60 * 60};
constexpr int64_t T0{1797100000};          //!< the date of the first verification
constexpr int64_t E0{T0 + 365 * DAY};      //!< its last second
constexpr int64_t B0{T0 + 600};            //!< the time of the block that carries it

const std::string ALICE{"alice-0001"};
const std::string BOB{"bob-0002"};
const std::string CAROL{"carol-0003"};

//! The first verification of alice: the approval of o_test_identity_provider_vectors.h.
const OIdentityVector FIRST{O_TESTIDP_USER_ID, O_TESTIDP_COUNTRY, O_TESTIDP_CURRENCY, O_TESTIDP_TIMESTAMP,
                            O_TESTIDP_EXPIRATION, O_TESTIDP_USER_SECRET_BYTE, O_TESTIDP_PROVIDER_SIG};

CKey SecretKey(unsigned char byte)
{
    std::vector<unsigned char> secret(32, byte);
    CKey key;
    key.Set(secret.begin(), secret.end(), /*fCompressedIn=*/true);
    return key;
}
std::string Hex(unsigned char byte) { return HexStr(SecretKey(byte).GetPubKey()); }
std::string Identity(const std::string& user) { return std::string{O_TESTIDP_ID} + ":" + user; }

//! The message of an approval, with the user's own signature added (made here, by the user's key).
OTransactions::CUserVerificationData Message(const OIdentityVector& v)
{
    OTransactions::CUserVerificationData data;
    data.user_id = v.user_id;
    data.identity_provider = O_TESTIDP_ID;
    data.country_code = v.country;
    data.birth_currency = v.currency;
    data.verification_data = O_TESTIDP_DATA;
    data.timestamp = v.timestamp;
    data.expiration = v.expiration;
    data.o_pubkey = SecretKey(v.user_secret_byte).GetPubKey();
    data.provider_sig = ParseHex(v.provider_sig);
    BOOST_REQUIRE(OTransactions::SignOMessageHash(SecretKey(v.user_secret_byte), data.GetHash(), data.user_sig));
    return data;
}

struct OIdentityRulesSetup : public BasicTestingSetup {
    std::unique_ptr<OConsensus::CIdentityUserDB> m_previous_identity_db;
    std::unique_ptr<OMeasurement::CMeasurementDB> m_previous_measurement_db;
    const CTransaction m_tx{CMutableTransaction{}};

    OIdentityRulesSetup()
    {
        m_previous_identity_db = std::move(OConsensus::g_brightid_db);
        m_previous_measurement_db = std::move(OMeasurement::g_measurement_db);
        OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        OMeasurement::g_measurement_db = std::make_unique<OMeasurement::CMeasurementDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        // The provider, as a test network node holds it after start-up.
        std::vector<Consensus::OLaunchIdentityProvider> providers;
        std::string error;
        BOOST_REQUIRE(OConsensus::ParseTestIdentityProviders({std::string{O_TESTIDP_ID} + ":" + O_TESTIDP_PROVIDER_KEY}, /*test_chain=*/true, providers, error));
        BOOST_REQUIRE(OConsensus::g_identity_provider_registry.LoadLaunchProviders(providers));
    }
    ~OIdentityRulesSetup()
    {
        OConsensus::g_identity_provider_registry.ClearForTest();
        OConsensus::g_brightid_db = std::move(m_previous_identity_db);
        OMeasurement::g_measurement_db = std::move(m_previous_measurement_db);
    }

    //! A block dated `block_time` carries the verification. True when it is stored.
    bool Apply(const OIdentityVector& v, int64_t block_time)
    {
        return OConsensus::ProcessUserVerification(Message(v), m_tx, /*height=*/10, block_time);
    }
    //! Does the key count as a verified user's at that time?
    bool Counts(unsigned char key, int64_t at) { return OConsensus::IsMeasurerVerified(SecretKey(key).GetPubKey(), at); }
    //! The key an identity is linked to ("" when none), and the identity a key is linked to.
    std::string KeyOf(const std::string& user) { return OConsensus::g_brightid_db->GetOAddress(Identity(user)).value_or(""); }
    std::string OwnerOf(unsigned char key) { return OConsensus::g_brightid_db->GetBrightIDAddress(Hex(key)).value_or(""); }
    VerifiedUser Record(const std::string& user)
    {
        const auto record{OConsensus::g_brightid_db->ReadUser(Identity(user))};
        BOOST_REQUIRE(record.has_value());
        return *record;
    }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_identity_rules_tests, OIdentityRulesSetup)

// Every approval used below is a good one: the provider's signature and the
// user's verify. What is refused further down is refused by a rule.
BOOST_AUTO_TEST_CASE(every_approval_of_the_tests_is_signed)
{
    for (const OIdentityVector* v : {&FIRST, &O_IDV_RENEWAL, &O_IDV_OTHER_COUNTRY, &O_IDV_OTHER_CURRENCY, &O_IDV_NEW_KEY, &O_IDV_THIRD_KEY,
                                     &O_IDV_ALICE_WITH_BOBS_KEY, &O_IDV_BOB, &O_IDV_BOB_WITH_ALICES_KEY, &O_IDV_BOB_WITH_ALICES_KEY_LATER,
                                     &O_IDV_CAROL_NO_EXPIRATION, &O_IDV_RENEWAL_AFTER_THE_END, &O_IDV_OTHER_COUNTRY_AFTER_THE_END,
                                     &O_IDV_NEW_KEY_AFTER_THE_END}) {
        const auto data{Message(*v)};
        BOOST_CHECK(data.IsValid());
        BOOST_CHECK_MESSAGE(OConsensus::ValidateProviderSignature(data), "the provider's signature of " << v->user_id << " dated " << v->timestamp);
        BOOST_CHECK(OConsensus::ValidateUserSignature(data));
    }
    // And each one is accepted for an identity that does not exist yet.
    BOOST_CHECK(Apply(O_IDV_OTHER_COUNTRY, B0));
    BOOST_CHECK_EQUAL(Record(ALICE).context_id, "DEU:OEUR");
}

BOOST_AUTO_TEST_CASE(the_country_and_the_birth_currency_are_for_life)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    BOOST_CHECK_EQUAL(Record(ALICE).context_id, "FRA:OEUR");

    // While the verification runs.
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_OTHER_COUNTRY, B0 + 4 * DAY), "a verification that gives another country is accepted");
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_OTHER_CURRENCY, B0 + 4 * DAY), "a verification that gives another birth currency is accepted");
    BOOST_CHECK_EQUAL(Record(ALICE).context_id, "FRA:OEUR");
    BOOST_CHECK_EQUAL(Record(ALICE).expiration_timestamp, E0);

    // After it has run out.
    const int64_t late{E0 + 2 * DAY};
    BOOST_CHECK(!Counts(0x71, late));
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_OTHER_COUNTRY_AFTER_THE_END, late), "a renewal after the end changes the country");
    BOOST_CHECK_EQUAL(Record(ALICE).context_id, "FRA:OEUR");
    BOOST_CHECK(!Counts(0x71, late));
    // The renewal that keeps them is accepted.
    BOOST_REQUIRE(Apply(O_IDV_RENEWAL_AFTER_THE_END, late));
    BOOST_CHECK_EQUAL(Record(ALICE).context_id, "FRA:OEUR");
    BOOST_CHECK_EQUAL(Record(ALICE).expiration_timestamp, E0 + 366 * DAY);
    BOOST_CHECK(Counts(0x71, late));
}

BOOST_AUTO_TEST_CASE(a_renewal_is_accepted_while_the_verification_runs)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    BOOST_CHECK(Counts(0x71, E0));
    BOOST_CHECK(!Counts(0x71, E0 + 1));

    BOOST_CHECK(Apply(O_IDV_RENEWAL, B0 + 3 * DAY));
    BOOST_CHECK_MESSAGE(Record(ALICE).expiration_timestamp == E0 + 2 * DAY,
                        "the renewal sent while the verification runs is ignored: it ends at " << Record(ALICE).expiration_timestamp << ", not " << E0 + 2 * DAY);
    BOOST_CHECK_EQUAL(Record(ALICE).verification_timestamp, T0 + 2 * DAY);
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x71));
    BOOST_CHECK(Counts(0x71, E0 + 2 * DAY));
    BOOST_CHECK(!Counts(0x71, E0 + 2 * DAY + 1));

    // A verification is accepted only if the provider dated it later than the one stored.
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_RENEWAL, B0 + 4 * DAY), "the same verification is accepted a second time");
    BOOST_CHECK_MESSAGE(!Apply(FIRST, B0 + 4 * DAY), "an older verification is accepted again");
    BOOST_CHECK_EQUAL(Record(ALICE).verification_timestamp, T0 + 2 * DAY);
    BOOST_CHECK_EQUAL(Record(ALICE).expiration_timestamp, E0 + 2 * DAY);
}

BOOST_AUTO_TEST_CASE(the_provider_links_a_new_key_at_most_once_in_30_days)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    // A renewal with the same key in between does not start the 30 days again.
    BOOST_CHECK(Apply(O_IDV_RENEWAL, B0 + 20 * DAY));

    // One second short of 30 days after the key was set: refused.
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_NEW_KEY, B0 + 30 * DAY - 1), "a new key is accepted less than 30 days after the key was set");
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x71));
    BOOST_CHECK(Counts(0x71, B0 + 30 * DAY));

    // 30 days: the new key is linked, the old one stops counting.
    BOOST_CHECK(Apply(O_IDV_NEW_KEY, B0 + 30 * DAY));
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x72), "the identity is not linked to its new key");
    BOOST_CHECK_EQUAL(OwnerOf(0x72), Identity(ALICE));
    BOOST_CHECK_EQUAL(OwnerOf(0x71), "");
    BOOST_CHECK(Counts(0x72, B0 + 30 * DAY));
    BOOST_CHECK_MESSAGE(!Counts(0x71, B0 + 30 * DAY), "the old key still counts as a verified user's");
    BOOST_CHECK_EQUAL(Record(ALICE).context_id, "FRA:OEUR");
    BOOST_CHECK_EQUAL(Record(ALICE).expiration_timestamp, E0); // what this approval says

    // The next change waits 30 days from this one.
    BOOST_CHECK(!Apply(O_IDV_THIRD_KEY, B0 + 60 * DAY - 1));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
    BOOST_CHECK(Apply(O_IDV_THIRD_KEY, B0 + 60 * DAY));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x73));
    BOOST_CHECK(Counts(0x73, B0 + 60 * DAY));
    BOOST_CHECK(!Counts(0x72, B0 + 60 * DAY));

    // The earlier verifications are public. Sent again, long after, they bring no old key back.
    for (const OIdentityVector* old : {&FIRST, &O_IDV_RENEWAL, &O_IDV_NEW_KEY, &O_IDV_THIRD_KEY}) {
        BOOST_CHECK_MESSAGE(!Apply(*old, B0 + 200 * DAY), "an earlier verification, dated " << old->timestamp << ", is accepted again");
    }
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x73));
    BOOST_CHECK_EQUAL(OwnerOf(0x71), "");
    BOOST_CHECK_EQUAL(OwnerOf(0x72), "");
    BOOST_CHECK_EQUAL(OwnerOf(0x73), Identity(ALICE));
}

// A renewal after the end may bring a new key (the key was set more than 30
// days before). The old key stops counting then too.
BOOST_AUTO_TEST_CASE(an_old_key_stops_counting_after_a_renewal_with_a_new_key)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    const int64_t late{E0 + 3 * DAY};
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY_AFTER_THE_END, late));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
    BOOST_CHECK(Counts(0x72, late));
    BOOST_CHECK_MESSAGE(!Counts(0x71, late), "the old key still counts as a verified user's after the renewal");
    BOOST_CHECK_MESSAGE(OwnerOf(0x71).empty(), "the old key is still linked to " << OwnerOf(0x71));
    BOOST_CHECK_MESSAGE(!Apply(FIRST, late + DAY), "the first verification is accepted again");
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
}

BOOST_AUTO_TEST_CASE(a_key_belongs_to_one_identity)
{
    BOOST_REQUIRE(Apply(FIRST, B0));

    // Another identity names alice's key: refused, and nothing is written for it.
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_BOB_WITH_ALICES_KEY, B0 + 2 * DAY), "a second identity is verified with a key that belongs to another");
    BOOST_CHECK_MESSAGE(OwnerOf(0x71) == Identity(ALICE), "the key of alice is now linked to " << OwnerOf(0x71));
    BOOST_CHECK(!OConsensus::g_brightid_db->ReadUser(Identity(BOB)).has_value());
    BOOST_CHECK_EQUAL(KeyOf(BOB), "");

    // With a key of its own it is verified.
    BOOST_REQUIRE(Apply(O_IDV_BOB, B0 + 2 * DAY));
    BOOST_CHECK(Counts(0x74, B0 + 2 * DAY));
    BOOST_CHECK_EQUAL(OwnerOf(0x74), Identity(BOB));

    // alice cannot move to bob's key, 30 days or not.
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_ALICE_WITH_BOBS_KEY, B0 + 40 * DAY), "an identity moves to a key that belongs to another");
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x71));
    BOOST_CHECK_EQUAL(OwnerOf(0x74), Identity(BOB));
    BOOST_CHECK(Counts(0x71, B0 + 40 * DAY));
    BOOST_CHECK(Counts(0x74, B0 + 40 * DAY));

    // A key that an identity has left is never accepted again: not for another identity.
    BOOST_CHECK(Apply(O_IDV_NEW_KEY, B0 + 40 * DAY)); // alice leaves 0x71
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_BOB_WITH_ALICES_KEY, B0 + 41 * DAY), // 39 days after bob's own key was set
                        "an identity is linked to a key that another has left");
    BOOST_CHECK_EQUAL(KeyOf(BOB), Hex(0x74));
    BOOST_CHECK_EQUAL(OwnerOf(0x74), Identity(BOB));
    BOOST_CHECK_MESSAGE(OwnerOf(0x71).empty(), "the key alice has left is linked to " << OwnerOf(0x71));
    BOOST_CHECK(Counts(0x74, B0 + 41 * DAY));
    BOOST_CHECK(!Counts(0x71, B0 + 41 * DAY));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
    BOOST_CHECK_EQUAL(OwnerOf(0x72), Identity(ALICE));
}

// Not for the identity that left it either, however long after.
BOOST_AUTO_TEST_CASE(an_identity_does_not_go_back_to_a_key_it_has_left)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, B0 + 30 * DAY)); // alice leaves 0x71
    const int64_t late{E0 + 3 * DAY};
    // Dated later than the one stored, same country and currency, more than 30 days after: only the key is wrong.
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_RENEWAL_AFTER_THE_END, late), "an identity goes back to a key it has left");
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
    BOOST_CHECK_MESSAGE(OwnerOf(0x71).empty(), "the key alice has left is linked to " << OwnerOf(0x71));
    BOOST_CHECK(!Counts(0x71, late));
    // With the key it has now, the renewal is accepted.
    BOOST_CHECK(Apply(O_IDV_NEW_KEY_AFTER_THE_END, late));
    BOOST_CHECK(Counts(0x72, late));
}

// And not for an identity that does not exist yet.
BOOST_AUTO_TEST_CASE(a_new_identity_is_not_verified_with_a_key_another_has_left)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, B0 + 30 * DAY)); // alice leaves 0x71
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_BOB_WITH_ALICES_KEY, B0 + 31 * DAY), "a new identity is verified with a key another has left");
    BOOST_CHECK(!OConsensus::g_brightid_db->ReadUser(Identity(BOB)).has_value());
    BOOST_CHECK_EQUAL(KeyOf(BOB), "");
    BOOST_CHECK(!Counts(0x71, B0 + 31 * DAY));
    // With a key nobody has had, the same identity is verified.
    BOOST_CHECK(Apply(O_IDV_BOB, B0 + 31 * DAY));
    BOOST_CHECK(Counts(0x74, B0 + 31 * DAY));
}

// An expiration of zero is one year from the date of the verification
// (decided 15 December 2026).
BOOST_AUTO_TEST_CASE(an_expiration_of_zero_is_one_year)
{
    BOOST_REQUIRE(Apply(O_IDV_CAROL_NO_EXPIRATION, B0));
    BOOST_CHECK_EQUAL(Record(CAROL).expiration_timestamp, T0 + 365 * DAY);
    BOOST_CHECK(Counts(0x75, T0 + 365 * DAY));
    BOOST_CHECK(!Counts(0x75, T0 + 365 * DAY + 1));
}

// A change of key leaves with its block: the identity is linked to its earlier
// key again, in both directions, and the record is what it was.
BOOST_AUTO_TEST_CASE(a_change_of_key_leaves_with_its_block)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    const uint256 before{OConsensus::g_brightid_db->GetStateHash()};

    const auto data{Message(O_IDV_NEW_KEY)};
    CMutableTransaction carrying;
    carrying.vin.emplace_back();
    carrying.vin[0].prevout.n = 0; // spends something: not a reward transaction
    carrying.vout.emplace_back(0, data.ToScript());
    CBlock block;
    block.vtx.push_back(MakeTransactionRef(carrying));
    const uint256 block_hash{uint256{92}};

    OConsensus::OJournalBegin(block_hash);
    OConsensus::OJournalNoteAhead();
    OConsensus::NoteOBlockRecords(block);
    OConsensus::OJournalStoreNoted();
    BOOST_CHECK(OConsensus::ProcessUserVerification(data, *block.vtx[0], /*height=*/10, /*block_time=*/B0 + 30 * DAY));
    OConsensus::OJournalEnd();
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x72), "the identity is not linked to its new key");
    BOOST_CHECK(OConsensus::g_brightid_db->GetStateHash() != before);

    BOOST_REQUIRE(OConsensus::UndoOBlockState(block_hash));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x71));
    BOOST_CHECK_EQUAL(OwnerOf(0x71), Identity(ALICE));
    BOOST_CHECK_EQUAL(OwnerOf(0x72), "");
    BOOST_CHECK(Counts(0x71, B0 + 30 * DAY));
    BOOST_CHECK(!Counts(0x72, B0 + 30 * DAY));
    BOOST_CHECK(OConsensus::g_brightid_db->GetStateHash() == before);
    // The key is not one the identity has left: a renewal with it is accepted,
    // and so is the change of key, when it comes again in another block.
    BOOST_CHECK(Apply(O_IDV_RENEWAL, B0 + 30 * DAY));
    BOOST_CHECK(Apply(O_IDV_NEW_KEY, B0 + 31 * DAY));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
}

// The record keeps the time of the block that set the key: the 30 days are
// counted from it. A renewal with the same key does not move it.
BOOST_AUTO_TEST_CASE(the_record_keeps_when_the_key_was_set)
{
    BOOST_CHECK_EQUAL(OConsensus::KEY_CHANGE_SECONDS, 30 * DAY);
    BOOST_REQUIRE(Apply(FIRST, B0));
    BOOST_CHECK_EQUAL(Record(ALICE).key_set_time, B0);
    BOOST_REQUIRE(Apply(O_IDV_RENEWAL, B0 + 20 * DAY));
    BOOST_CHECK_EQUAL(Record(ALICE).key_set_time, B0);
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, B0 + 31 * DAY));
    BOOST_CHECK_EQUAL(Record(ALICE).key_set_time, B0 + 31 * DAY);
    // Written and read back.
    DataStream ss{};
    ss << Record(ALICE);
    VerifiedUser read;
    ss >> read;
    BOOST_CHECK_EQUAL(read.key_set_time, B0 + 31 * DAY);
    BOOST_CHECK_EQUAL(read.context_id, "FRA:OEUR");
    // A block dated before the one that set the key (block times may step back a little): no change of key.
    BOOST_CHECK(!Apply(O_IDV_THIRD_KEY, B0 + 31 * DAY - 100));
    // A key the identity has left does not count, even if a link to it were left behind.
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("someone-else", Hex(0x71)));
    BOOST_CHECK(!Counts(0x71, B0 + 32 * DAY));
    // Unlinking a user removes the link of its key only when the key is that user's.
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("a", Hex(0x76)));
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("b", Hex(0x76))); // by hand: the key now reads as b's
    BOOST_REQUIRE(OConsensus::g_brightid_db->UnlinkAddresses("a"));
    BOOST_CHECK_EQUAL(OwnerOf(0x76), "b");
    // The same when a user moves to another key: the link of its earlier key is left alone when
    // that key reads as another's by now.
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("c", Hex(0x77)));
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("d", Hex(0x77))); // by hand: the key now reads as d's
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("c", Hex(0x78)));
    BOOST_CHECK_EQUAL(OwnerOf(0x77), "d");
    BOOST_CHECK_EQUAL(OwnerOf(0x78), "c");
}

// The mark of a key an identity has left: written when the key is replaced,
// part of the state the nodes compare, and gone when the block leaves.
BOOST_AUTO_TEST_CASE(the_mark_of_a_key_left)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    BOOST_CHECK(!OConsensus::g_brightid_db->IsKeyLeft(Hex(0x71)));
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, B0 + 30 * DAY));
    BOOST_CHECK(OConsensus::g_brightid_db->IsKeyLeft(Hex(0x71)));
    BOOST_CHECK(!OConsensus::g_brightid_db->IsKeyLeft(Hex(0x72)));
    // A renewal with the same key leaves no mark.
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY_AFTER_THE_END, E0 + 3 * DAY));
    BOOST_CHECK(!OConsensus::g_brightid_db->IsKeyLeft(Hex(0x72)));
    // A user whose earlier key reads as another's by now does not mark it.
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("c", Hex(0x77)));
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("d", Hex(0x77)));
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses("c", Hex(0x78)));
    BOOST_CHECK(!OConsensus::g_brightid_db->IsKeyLeft(Hex(0x77)));
    // Unlinking a user (the undo of its first verification) marks nothing.
    BOOST_REQUIRE(OConsensus::g_brightid_db->UnlinkAddresses("c"));
    BOOST_CHECK(!OConsensus::g_brightid_db->IsKeyLeft(Hex(0x78)));
    // The mark is in the state hash.
    const uint256 marked{OConsensus::g_brightid_db->GetStateHash()};
    BOOST_REQUIRE(OConsensus::g_brightid_db->LinkAddresses(Identity(ALICE), Hex(0x71))); // as the undo of a block does
    BOOST_CHECK(!OConsensus::g_brightid_db->IsKeyLeft(Hex(0x71)));
    BOOST_CHECK(OConsensus::g_brightid_db->IsKeyLeft(Hex(0x72)));
    BOOST_CHECK(OConsensus::g_brightid_db->GetStateHash() != marked);
}

// A key linked by the provider's mistake (the wrong wallet, or someone who
// passed for the user): after a change of key, the provider may change the key
// once more within 7 days, by the time of the blocks, without waiting the 30
// days. One correction for one change (decided 17 December 2026).
BOOST_AUTO_TEST_CASE(a_key_linked_by_mistake_is_corrected_once_within_7_days)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    // The first verification is not a change of key: nothing to correct.
    BOOST_CHECK(!Apply(O_IDV_NEW_KEY, B0 + DAY));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x71));

    const int64_t change{B0 + 30 * DAY};
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, change)); // 0x72, by mistake
    // Not in a block dated before the change, and not one second after the 7 days.
    BOOST_CHECK(!Apply(O_IDV_THIRD_KEY, change - 100));
    BOOST_CHECK(!Apply(O_IDV_THIRD_KEY, change + 7 * DAY + 1));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
    // At 7 days: corrected.
    const int64_t corrected{change + 7 * DAY};
    BOOST_CHECK_MESSAGE(Apply(O_IDV_THIRD_KEY, corrected), "the key linked by mistake is not corrected within 7 days");
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x73), "the identity is not linked to the corrected key");
    BOOST_CHECK(Counts(0x73, corrected));
    BOOST_CHECK(!Counts(0x72, corrected));
    BOOST_CHECK_EQUAL(OwnerOf(0x72), "");
    // The key linked by mistake is one the identity has left: never accepted again.
    BOOST_CHECK_MESSAGE(OConsensus::g_brightid_db->IsKeyLeft(Hex(0x72)), "the key linked by mistake is not marked as left");

    // One correction: the next change waits 30 days, counted from the correction.
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_ALICE_WITH_BOBS_KEY, corrected + DAY), "a second correction is accepted");
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_ALICE_WITH_BOBS_KEY, corrected + 30 * DAY - 1), "the 30 days are not counted from the correction");
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x73), "the identity has left the corrected key");
    BOOST_CHECK(Apply(O_IDV_ALICE_WITH_BOBS_KEY, corrected + 30 * DAY)); // 0x74: nobody has it here
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x74));

    // That was a change of key again: it can be corrected, once.
    BOOST_CHECK_MESSAGE(Apply(O_IDC_FIFTH_KEY, corrected + 31 * DAY), "a later change of key is not corrected");
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x79), "the identity is not linked to the corrected key");
    BOOST_CHECK(!Apply(O_IDC_SIXTH_KEY, corrected + 32 * DAY));
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x79), "the identity has left the corrected key");
}

// A renewal with the key in place does not use the correction, and does not
// move the 7 days.
BOOST_AUTO_TEST_CASE(a_renewal_does_not_use_the_correction_nor_move_the_7_days)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    const int64_t change{B0 + 30 * DAY};
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, change));
    BOOST_REQUIRE(Apply(O_IDC_RENEWAL_SECOND_KEY, change + 3 * DAY));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
    BOOST_CHECK_EQUAL(Record(ALICE).expiration_timestamp, E0 + 5 * DAY);
    BOOST_CHECK(!Apply(O_IDV_THIRD_KEY, change + 7 * DAY + 1)); // 7 days from the change, not from the renewal
    BOOST_CHECK_MESSAGE(Apply(O_IDV_THIRD_KEY, change + 7 * DAY), "a renewal has used the correction");
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x73), "the identity is not linked to the corrected key");
}

// A correction that is refused for its key (the key of another, or a key an
// identity has left) does not use the correction.
BOOST_AUTO_TEST_CASE(a_refused_correction_does_not_use_it)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    BOOST_REQUIRE(Apply(O_IDV_BOB, B0)); // 0x74 is bob's
    const int64_t change{B0 + 30 * DAY};
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, change));
    BOOST_CHECK(!Apply(O_IDV_ALICE_WITH_BOBS_KEY, change + DAY));  // the key of another
    BOOST_CHECK(!Apply(O_IDV_RENEWAL_AFTER_THE_END, change + DAY)); // 0x71: a key alice has left
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
    BOOST_CHECK_EQUAL(OwnerOf(0x74), Identity(BOB));
    BOOST_CHECK_MESSAGE(Apply(O_IDV_THIRD_KEY, change + 2 * DAY), "a refused correction has used the correction");
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x73), "the identity is not linked to the corrected key");
}

// A correction leaves with its block: the identity is linked to the key it had,
// that key is not one it has left, and the correction can come again.
BOOST_AUTO_TEST_CASE(a_correction_leaves_with_its_block)
{
    BOOST_REQUIRE(Apply(FIRST, B0));
    const int64_t change{B0 + 30 * DAY};
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, change));
    const uint256 before{OConsensus::g_brightid_db->GetStateHash()};

    const auto data{Message(O_IDV_THIRD_KEY)};
    CMutableTransaction carrying;
    carrying.vin.emplace_back();
    carrying.vin[0].prevout.n = 0; // spends something: not a reward transaction
    carrying.vout.emplace_back(0, data.ToScript());
    CBlock block;
    block.vtx.push_back(MakeTransactionRef(carrying));
    const uint256 block_hash{uint256{93}};

    OConsensus::OJournalBegin(block_hash);
    OConsensus::OJournalNoteAhead();
    OConsensus::NoteOBlockRecords(block);
    OConsensus::OJournalStoreNoted();
    BOOST_CHECK_MESSAGE(OConsensus::ProcessUserVerification(data, *block.vtx[0], /*height=*/11, /*block_time=*/change + DAY),
                        "the key linked by mistake is not corrected within 7 days");
    OConsensus::OJournalEnd();
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x73), "the identity is not linked to the corrected key");
    BOOST_CHECK_MESSAGE(OConsensus::g_brightid_db->IsKeyLeft(Hex(0x72)), "the key linked by mistake is not marked as left");

    BOOST_REQUIRE(OConsensus::UndoOBlockState(block_hash));
    BOOST_CHECK_EQUAL(KeyOf(ALICE), Hex(0x72));
    BOOST_CHECK_EQUAL(OwnerOf(0x72), Identity(ALICE));
    BOOST_CHECK_EQUAL(OwnerOf(0x73), "");
    BOOST_CHECK(!OConsensus::g_brightid_db->IsKeyLeft(Hex(0x72)));
    BOOST_CHECK(!OConsensus::g_brightid_db->IsKeyLeft(Hex(0x73)));
    BOOST_CHECK(OConsensus::g_brightid_db->GetStateHash() == before);
    // The correction comes again in another block, and is then used.
    BOOST_CHECK_MESSAGE(Apply(O_IDV_THIRD_KEY, change + 2 * DAY), "the correction is not accepted after its block has left");
    BOOST_CHECK_MESSAGE(!Apply(O_IDV_ALICE_WITH_BOBS_KEY, change + 3 * DAY), "a second correction is accepted");
    BOOST_CHECK_MESSAGE(KeyOf(ALICE) == Hex(0x73), "the identity is not linked to the corrected key");
}

// The record keeps whether the key can still be corrected.
BOOST_AUTO_TEST_CASE(the_record_keeps_whether_the_key_can_be_corrected)
{
    BOOST_CHECK_EQUAL(OConsensus::KEY_CORRECTION_SECONDS, 7 * DAY);
    BOOST_REQUIRE(Apply(FIRST, B0));
    BOOST_CHECK(!Record(ALICE).key_correction_open);
    BOOST_REQUIRE(Apply(O_IDV_RENEWAL, B0 + DAY));
    BOOST_CHECK(!Record(ALICE).key_correction_open);
    const int64_t change{B0 + 30 * DAY};
    BOOST_REQUIRE(Apply(O_IDV_NEW_KEY, change));
    BOOST_CHECK(Record(ALICE).key_correction_open);
    BOOST_REQUIRE(Apply(O_IDC_RENEWAL_SECOND_KEY, change + DAY));
    BOOST_CHECK(Record(ALICE).key_correction_open);
    BOOST_CHECK_EQUAL(Record(ALICE).key_set_time, change);
    // Written and read back.
    DataStream ss{};
    ss << Record(ALICE);
    VerifiedUser read;
    ss >> read;
    BOOST_CHECK(read.key_correction_open);
    BOOST_CHECK_EQUAL(read.key_set_time, change);
    BOOST_CHECK(ss.empty());
    BOOST_REQUIRE(Apply(O_IDV_THIRD_KEY, change + 2 * DAY));
    BOOST_CHECK(!Record(ALICE).key_correction_open);
    BOOST_CHECK_EQUAL(Record(ALICE).key_set_time, change + 2 * DAY);
}

BOOST_AUTO_TEST_SUITE_END()
