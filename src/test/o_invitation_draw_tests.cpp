// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// Who is asked to measure: the pool of eligible users and the draw every node
// agrees on (issue #16, decided 13 December 2026: nobody invites, the people
// asked are drawn at random from the pool of eligible users).

#include <consensus/brightid_integration.h>
#include <consensus/o_brightid_db.h>
#include <hash.h>
#include <key.h>
#include <measurement/measurement_system.h>
#include <measurement/o_invitation_draw.h>
#include <pubkey.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace OMeasurement;

namespace {
constexpr int64_t NOW{1'800'000'000};
constexpr int64_t YEAR{365 * 24 * 60 * 60};

//! The same key for the same number in every run: the draws below are fixed.
CPubKey Key(int n)
{
    std::vector<unsigned char> secret(32, 0);
    secret[30] = static_cast<unsigned char>(n >> 8);
    secret[31] = static_cast<unsigned char>(n & 0xff);
    secret[0] = 0x01;
    CKey key;
    key.Set(secret.begin(), secret.end(), /*fCompressedIn=*/true);
    return key.GetPubKey();
}

std::vector<CPubKey> Keys(int from, int to)
{
    std::vector<CPubKey> keys;
    for (int n = from; n <= to; ++n) keys.push_back(Key(n));
    return keys;
}

struct Person {
    std::string id;
    int key;
    std::string context{"USA:OUSD"};
    BrightIDStatus status{BrightIDStatus::VERIFIED};
    bool active{true};
    int64_t expires{NOW + YEAR};
    bool linked{true};
};

void Add(OConsensus::CIdentityUserDB& db, const Person& p)
{
    VerifiedUser user;
    user.brightid_address = p.id;
    user.context_id = p.context;
    user.status = p.status;
    user.is_active = p.active;
    user.verification_timestamp = NOW - YEAR;
    user.expiration_timestamp = p.expires;
    BOOST_REQUIRE(db.WriteUser(p.id, user));
    if (p.linked) BOOST_REQUIRE(db.LinkAddresses(p.id, HexStr(Key(p.key))));
}

bool Sorted(const std::vector<CPubKey>& keys)
{
    return std::is_sorted(keys.begin(), keys.end(), [](const CPubKey& a, const CPubKey& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end());
    });
}

//! One number for a list of keys, order included.
uint256 Fingerprint(const std::vector<CPubKey>& keys)
{
    HashWriter hasher{};
    for (const CPubKey& key : keys) hasher << key;
    return hasher.GetSHA256();
}

uint256 Seed(int height) { return InvitationDrawSeed(uint256{7}, "OUSD", MeasurementType::WATER_PRICE, height); }
} // namespace

BOOST_FIXTURE_TEST_SUITE(o_invitation_draw_tests, BasicTestingSetup)

// Who is in the pool.
BOOST_AUTO_TEST_CASE(the_pool_is_verified_live_users_born_in_the_currency)
{
    OConsensus::CIdentityUserDB db(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
    Add(db, {.id = "provider:alice", .key = 1});
    Add(db, {.id = "provider:bob", .key = 2});
    Add(db, {.id = "provider:carol", .key = 3, .context = "MEX:OMXN"});                    // born in another currency
    Add(db, {.id = "provider:dave", .key = 4, .context = "FRA:OEUR"});
    Add(db, {.id = "provider:erin", .key = 5, .status = BrightIDStatus::UNVERIFIED});      // not verified
    Add(db, {.id = "provider:frank", .key = 6, .active = false});                          // not active
    Add(db, {.id = "provider:grace", .key = 7, .expires = NOW - 1});                       // verification ran out
    Add(db, {.id = "provider:heidi", .key = 8, .expires = NOW});                           // last second of the verification
    Add(db, {.id = "provider:ivan", .key = 9, .linked = false});                           // no key
    Add(db, {.id = "provider:judy", .key = 10, .context = "OUSD"});                        // no country: not a birth currency record
    Add(db, {.id = "provider:mallory", .key = 11, .context = "USA:OUSDX"});                // another code that starts alike

    const auto pool{EligibleMeasurers(db, "OUSD", NOW)};
    BOOST_CHECK((pool == [] { auto k{std::vector<CPubKey>{Key(1), Key(2), Key(8)}}; std::sort(k.begin(), k.end(), [](const CPubKey& a, const CPubKey& b) { return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end()); }); return k; }()));
    BOOST_CHECK(Sorted(pool));

    // Judged at the time of the block: a second later the last one is out, a
    // year earlier the one whose verification ran out is in.
    BOOST_CHECK_EQUAL(EligibleMeasurers(db, "OUSD", NOW + 1).size(), 2U);
    BOOST_CHECK_EQUAL(EligibleMeasurers(db, "OUSD", NOW - YEAR).size(), 4U);
    // Other currencies have their own pool; a currency nobody was born in has none.
    BOOST_CHECK((EligibleMeasurers(db, "OMXN", NOW) == std::vector<CPubKey>{Key(3)}));
    BOOST_CHECK((EligibleMeasurers(db, "OEUR", NOW) == std::vector<CPubKey>{Key(4)}));
    BOOST_CHECK(EligibleMeasurers(db, "OJPY", NOW).empty());
    BOOST_CHECK(EligibleMeasurers(db, "", NOW).empty());
    // The fiat code is not the O currency: the pool is by O currency.
    BOOST_CHECK(EligibleMeasurers(db, "USD", NOW).empty());
}

// Two nodes that verified the same users in a different order have the same pool.
BOOST_AUTO_TEST_CASE(the_pool_does_not_depend_on_the_order_users_were_written)
{
    OConsensus::CIdentityUserDB first(1 << 20, true, false), second(1 << 20, true, false);
    for (int n = 1; n <= 40; ++n) Add(first, {.id = "p:user" + std::to_string(n), .key = n});
    for (int n = 40; n >= 1; --n) Add(second, {.id = "p:user" + std::to_string(n), .key = n});
    const auto a{EligibleMeasurers(first, "OUSD", NOW)}, b{EligibleMeasurers(second, "OUSD", NOW)};
    BOOST_CHECK_EQUAL(a.size(), 40U);
    BOOST_CHECK(a == b);
    BOOST_CHECK(Sorted(a));
    // Two identities linked to one key: the key is in the pool once.
    Add(first, {.id = "p:twin", .key = 7});
    BOOST_CHECK_EQUAL(EligibleMeasurers(first, "OUSD", NOW).size(), 40U);
}

// The draw: the same people on every node.
BOOST_AUTO_TEST_CASE(the_same_pool_and_seed_draw_the_same_people)
{
    const auto pool{Keys(1, 50)};
    auto reversed{pool};
    std::reverse(reversed.begin(), reversed.end());
    auto with_doubles{pool};
    with_doubles.insert(with_doubles.end(), pool.begin(), pool.begin() + 10);

    const auto drawn{DrawMeasurers(pool, 10, Seed(100))};
    BOOST_CHECK_EQUAL(drawn.size(), 10U);
    BOOST_CHECK(drawn == DrawMeasurers(pool, 10, Seed(100)));
    BOOST_CHECK(drawn == DrawMeasurers(reversed, 10, Seed(100)));     // the order given does not count
    BOOST_CHECK(drawn == DrawMeasurers(with_doubles, 10, Seed(100))); // nor a key given twice
    // Nobody twice, everybody from the pool.
    BOOST_CHECK_EQUAL(std::set<CPubKey>(drawn.begin(), drawn.end()).size(), 10U);
    for (const CPubKey& key : drawn) BOOST_CHECK(std::find(pool.begin(), pool.end(), key) != pool.end());
    // Asking for fewer gives the first of the same draw.
    const auto five{DrawMeasurers(pool, 5, Seed(100))};
    BOOST_CHECK(std::equal(five.begin(), five.end(), drawn.begin()));
    // Another block, other people.
    BOOST_CHECK(drawn != DrawMeasurers(pool, 10, Seed(101)));

    // The draw is part of what nodes agree on: a change of the algorithm, of
    // the generator or of the seed changes this number, and is a change of
    // the rules of the chain. (The number was read from this code, not
    // computed apart from it: it guards against a silent change, it does not
    // prove the draw right.)
    BOOST_CHECK_EQUAL(Fingerprint(drawn).GetHex(), "b985d9f7ca6df032c36674d6d7a27471d8fd6dd168824c4743cdcb1dfeb9ae14");
}

BOOST_AUTO_TEST_CASE(small_pools_and_empty_requests)
{
    const auto pool{Keys(1, 4)};
    // More asked than there are: everybody, once.
    const auto all{DrawMeasurers(pool, 10, Seed(5))};
    BOOST_CHECK_EQUAL(all.size(), 4U);
    BOOST_CHECK_EQUAL(std::set<CPubKey>(all.begin(), all.end()).size(), 4U);
    BOOST_CHECK(DrawMeasurers(pool, 4, Seed(5)) == all);
    BOOST_CHECK(DrawMeasurers(pool, 0, Seed(5)).empty());
    BOOST_CHECK(DrawMeasurers(pool, -3, Seed(5)).empty());
    BOOST_CHECK(DrawMeasurers({}, 10, Seed(5)).empty());
    BOOST_CHECK((DrawMeasurers({Key(1)}, 1, Seed(5)) == std::vector<CPubKey>{Key(1)}));
}

BOOST_AUTO_TEST_CASE(the_seed_is_made_of_the_block_the_currency_the_kind_and_the_height)
{
    const uint256 base{InvitationDrawSeed(uint256{7}, "OUSD", MeasurementType::WATER_PRICE, 100)};
    BOOST_CHECK(base == InvitationDrawSeed(uint256{7}, "OUSD", MeasurementType::WATER_PRICE, 100));
    BOOST_CHECK(base != InvitationDrawSeed(uint256{8}, "OUSD", MeasurementType::WATER_PRICE, 100));
    BOOST_CHECK(base != InvitationDrawSeed(uint256{7}, "OEUR", MeasurementType::WATER_PRICE, 100));
    BOOST_CHECK(base != InvitationDrawSeed(uint256{7}, "OUSD", MeasurementType::EXCHANGE_RATE, 100));
    BOOST_CHECK(base != InvitationDrawSeed(uint256{7}, "OUSD", MeasurementType::WATER_PRICE, 101));
    BOOST_CHECK(!base.IsNull());
}

// Everybody has the same chance, and the place in the pool gives none: over
// 3,000 blocks, one person drawn among ten, each is drawn about 300 times.
BOOST_AUTO_TEST_CASE(everybody_has_the_same_chance)
{
    const auto pool{Keys(1, 10)};
    std::map<CPubKey, int> times;
    for (int height = 1; height <= 3000; ++height) {
        const auto drawn{DrawMeasurers(pool, 1, Seed(height))};
        BOOST_REQUIRE_EQUAL(drawn.size(), 1U);
        ++times[drawn[0]];
    }
    BOOST_CHECK_EQUAL(times.size(), 10U);
    for (const auto& [key, count] : times) {
        BOOST_CHECK_MESSAGE(count >= 240 && count <= 360, "one person was drawn " << count << " times of 3,000");
    }
    // Three drawn among ten: each is among them about 900 times, and each place of the draw is fair too.
    std::map<CPubKey, int> among, last_place;
    for (int height = 1; height <= 3000; ++height) {
        const auto drawn{DrawMeasurers(pool, 3, Seed(height))};
        for (const CPubKey& key : drawn) ++among[key];
        ++last_place[drawn[2]];
    }
    for (const auto& [key, count] : among) BOOST_CHECK_MESSAGE(count >= 800 && count <= 1000, "one person was among the three " << count << " times of 3,000");
    BOOST_CHECK_EQUAL(last_place.size(), 10U);
    for (const auto& [key, count] : last_place) BOOST_CHECK_MESSAGE(count >= 240 && count <= 360, "one person was third " << count << " times of 3,000");
}

BOOST_AUTO_TEST_SUITE_END()
