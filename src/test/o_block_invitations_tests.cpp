// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// The invitations a block carries (issue #16, decided 13 December 2026:
// nobody invites; the people asked are drawn from the eligible users, and the
// invitations travel as extra outputs on the miner's reward transaction).

#include <chainparams.h>
#include <common/args.h>
#include <consensus/brightid_integration.h>
#include <consensus/o_brightid_db.h>
#include <consensus/validation.h>
#include <hash.h>
#include <key.h>
#include <measurement/measurement_system.h>
#include <measurement/o_block_invitations.h>
#include <measurement/o_invitation_draw.h>
#include <measurement/o_measurement_db.h>
#include <primitives/block.h>
#include <primitives/o_transactions.h>
#include <pubkey.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/chaintype.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace OMeasurement;
using OTransactions::CMeasurementInviteData;

namespace {
constexpr int64_t NOW{1'800'000'000};
constexpr int64_t YEAR{365 * 24 * 60 * 60};
constexpr int64_t HOUR{60 * 60};
const uint256 PREVIOUS{uint256{9}};

//! The same key for the same number in every run.
CPubKey Key(int n)
{
    std::vector<unsigned char> secret(32, 0);
    secret[0] = 0x01;
    secret[30] = static_cast<unsigned char>(n >> 8);
    secret[31] = static_cast<unsigned char>(n & 0xff);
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

void AddUser(OConsensus::CIdentityUserDB& db, int n, const std::string& context = "USA:OUSD", int64_t expires = NOW + YEAR,
             BrightIDStatus status = BrightIDStatus::VERIFIED, bool active = true)
{
    VerifiedUser user;
    user.brightid_address = "p:user" + std::to_string(n);
    user.context_id = context;
    user.status = status;
    user.is_active = active;
    user.verification_timestamp = NOW - YEAR;
    user.expiration_timestamp = expires;
    BOOST_REQUIRE(db.WriteUser(user.brightid_address, user));
    BOOST_REQUIRE(db.LinkAddresses(user.brightid_address, HexStr(Key(n))));
}

uint256 Id(const std::string& what, int n) { return (HashWriter{} << what << n).GetSHA256(); }

void AddWater(CMeasurementDB& db, int n, int64_t when, const std::string& currency = "USD")
{
    WaterPriceMeasurement m;
    m.measurement_id = Id("water" + currency, n);
    m.currency_code = currency;
    m.price = 1'500'000;
    m.price_per_liter = 1'500'000;
    m.timestamp = when;
    BOOST_REQUIRE(db.WriteWaterPrice(m.measurement_id, m));
}

void AddRate(CMeasurementDB& db, int n, int64_t when)
{
    ExchangeRateMeasurement m;
    m.measurement_id = Id("rate", n);
    m.from_currency = "OUSD";
    m.to_currency = "USD";
    m.exchange_rate = 1.0;
    m.timestamp = when;
    BOOST_REQUIRE(db.WriteExchangeRate(m.measurement_id, m));
}

//! An invitation as a block stored it, dated `when`.
//! Not open unless asked: it has served, so that a case about the share measured is not also one about
//! the invitations still out.
void AddInvite(CMeasurementDB& db, int n, int64_t when, MeasurementType type = MeasurementType::WATER_PRICE, const std::string& currency = "USD",
               bool open = false)
{
    MeasurementInvite invite;
    invite.invite_id = Id("invite" + currency + std::to_string(static_cast<int>(type)), n);
    invite.invited_user = Key(1);
    invite.type = type;
    invite.currency_code = currency;
    invite.created_at = when;
    invite.expires_at = when + 72 * HOUR;
    invite.is_used = !open;
    BOOST_REQUIRE(db.WriteInvite(invite.invite_id, invite));
}

//! A measurement as a block stores it for an invited person: it names the
//! invitation it answers. `measurer` is the number of the user's key.
uint256 AddMeasuredWater(CMeasurementDB& db, int n, int64_t when, int measurer, bool offline = false, const std::string& currency = "USD")
{
    WaterPriceMeasurement m;
    m.measurement_id = Id("measured-water" + currency, n);
    m.submitter = Key(measurer);
    m.currency_code = currency;
    m.price = 1'500'000;
    m.price_per_liter = 1'500'000;
    m.timestamp = when;
    m.block_height = 101;
    m.is_validated = true;
    m.invite_id = Id("answered-invitation-water" + currency, n);
    m.source = offline ? MeasurementSource::USER_OFFLINE : MeasurementSource::USER_ONLINE;
    BOOST_REQUIRE(db.WriteWaterPrice(m.measurement_id, m));
    return m.measurement_id;
}

uint256 AddMeasuredRate(CMeasurementDB& db, int n, int64_t when, int measurer)
{
    ExchangeRateMeasurement m;
    m.measurement_id = Id("measured-rate", n);
    m.submitter = Key(measurer);
    m.from_currency = "OUSD";
    m.to_currency = "USD";
    m.exchange_rate = 1.0;
    m.timestamp = when;
    m.block_height = 101;
    m.is_validated = true;
    m.invite_id = Id("answered-invitation-rate", n);
    BOOST_REQUIRE(db.WriteExchangeRate(m.measurement_id, m));
    return m.measurement_id;
}

//! The number of the day is reached for both kinds in USD: no invitation to measure goes out.
void FillTheDay(CMeasurementDB& db)
{
    for (int n = 1; n <= 200; ++n) {
        AddWater(db, 5000 + n, NOW - HOUR);
        AddRate(db, 5000 + n, NOW - HOUR);
    }
}

//! The record a block stores for an invitation to validate: one seat of the measurement.
void StoreSeat(CMeasurementDB& db, const CMeasurementInviteData& i)
{
    MeasurementInvite invite;
    invite.invite_id = i.invite_id;
    invite.invited_user = i.invited_user.GetPubKey();
    invite.type = i.measurement_type == 0x12 ? MeasurementType::WATER_PRICE_OFFLINE_VALIDATION :
                  i.measurement_type == 0x15 ? MeasurementType::ONLINE_WATER_PRICE_VALIDATION : MeasurementType::ONLINE_EXCHANGE_VALIDATION;
    invite.measurement_id = i.measurement_id;
    invite.currency_code = i.currency_code;
    invite.created_at = i.created_at;
    invite.expires_at = i.expires_at;
    BOOST_REQUIRE(db.WriteInvite(invite.invite_id, invite));
}

//! How many measurements wait for validators, as the database keeps them.
int Waiting(const CMeasurementDB& db)
{
    int count{0};
    db.ForEachAwaitingValidators([&](const CMeasurementDB::AwaitingValidation&) { ++count; return true; });
    return count;
}

//! The three kinds of invitation to validate: an offline water price, an online one, an exchange rate.
bool IsValidationKind(uint8_t kind) { return kind == 0x12 || kind == 0x15 || kind == 0x16; }

std::vector<CMeasurementInviteData> ValidationsOf(const std::vector<CMeasurementInviteData>& invitations)
{
    std::vector<CMeasurementInviteData> found;
    for (const auto& i : invitations) {
        if (IsValidationKind(i.measurement_type)) found.push_back(i);
    }
    return found;
}

int Count(const std::vector<CMeasurementInviteData>& invitations, uint8_t kind, const std::string& currency)
{
    return static_cast<int>(std::count_if(invitations.begin(), invitations.end(), [&](const CMeasurementInviteData& i) {
        return i.measurement_type == kind && i.currency_code == currency;
    }));
}

//! One number for a list of invitations, order included.
uint256 Fingerprint(const std::vector<CMeasurementInviteData>& invitations)
{
    HashWriter hasher{};
    for (const auto& i : invitations) hasher << i;
    return hasher.GetSHA256();
}

CBlock BlockWith(const std::vector<CTxOut>& extra_outputs)
{
    CMutableTransaction coinbase;
    coinbase.vin.resize(1);
    coinbase.vin[0].prevout.SetNull();
    coinbase.vin[0].scriptSig = CScript() << 102 << OP_0;
    coinbase.vout.emplace_back(50 * COIN, CScript() << OP_TRUE);
    coinbase.vout.insert(coinbase.vout.end(), extra_outputs.begin(), extra_outputs.end());
    coinbase.vout.emplace_back(0, CScript() << OP_RETURN << std::vector<unsigned char>(36, 0xaa)); // as a commitment would be
    CBlock block;
    block.vtx.push_back(MakeTransactionRef(coinbase));
    return block;
}

struct Databases : BasicTestingSetup {
    OConsensus::CIdentityUserDB identity{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
    CMeasurementDB measurements{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
    std::vector<CMeasurementInviteData> Invitations(int height = 102, const uint256& previous = PREVIOUS, int64_t time = NOW)
    {
        return BlockInvitations(identity, measurements, previous, time, height, /*min_pool=*/1);
    }
};
} // namespace

BOOST_FIXTURE_TEST_SUITE(o_block_invitations_tests, Databases)

// The number a draw asks for: what is missing of 200 a day, divided by the
// share of invitations answered. (Expected values worked out apart from the
// code, in exact fractions: ceil((200 - m) / share); share = 1/2 under 20
// invitations whose time to answer is over, else served / made kept between
// 1/10 and 1.)
BOOST_AUTO_TEST_CASE(how_many_a_draw_wants)
{
    // Too few invitations whose time is over: one answer for two.
    BOOST_CHECK_EQUAL(InvitationsWanted(0, 0, 0), 400);
    BOOST_CHECK_EQUAL(InvitationsWanted(1, 0, 0), 398);
    BOOST_CHECK_EQUAL(InvitationsWanted(100, 0, 0), 200);
    BOOST_CHECK_EQUAL(InvitationsWanted(199, 0, 0), 2);
    BOOST_CHECK_EQUAL(InvitationsWanted(-3, 0, 0), 400);
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 19, 0), 20);
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 19, 19), 20);
    BOOST_CHECK_EQUAL(InvitationsWanted(1, 3, 3), 398);
    // The number of the day is reached: nothing.
    BOOST_CHECK_EQUAL(InvitationsWanted(200, 0, 0), 0);
    BOOST_CHECK_EQUAL(InvitationsWanted(5000, 0, 0), 0);
    BOOST_CHECK_EQUAL(InvitationsWanted(200, 1'000'000, 0), 0);
    // Measured, from 20 invitations whose time is over.
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 20, 10), 20);    // one for two
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 40, 10), 40);    // one for four
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 100, 25), 40);
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 100, 75), 14);   // three for four: 10 * 4 / 3, rounded up
    BOOST_CHECK_EQUAL(InvitationsWanted(150, 200, 150), 67);
    BOOST_CHECK_EQUAL(InvitationsWanted(199, 300, 199), 2);   // 300 / 199, rounded up
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 1000, 333), 31); // 10 * 1000 / 333, rounded up
    BOOST_CHECK_EQUAL(InvitationsWanted(0, 100, 11), 1819);   // 200 * 100 / 11, rounded up
    // Never above one answer per invitation.
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 100, 100), 10);
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 100, 150), 10);
    // Never below one answer for ten.
    BOOST_CHECK_EQUAL(InvitationsWanted(0, 100, 10), 2000);   // one for ten exactly
    BOOST_CHECK_EQUAL(InvitationsWanted(0, 100, 9), 2000);
    BOOST_CHECK_EQUAL(InvitationsWanted(196, 100, 2), 40);
    BOOST_CHECK_EQUAL(InvitationsWanted(197, 20, 0), 30);
    BOOST_CHECK_EQUAL(InvitationsWanted(197, 20, 1), 30);
    BOOST_CHECK_EQUAL(InvitationsWanted(197, 20, 2), 30);     // one for ten exactly
    BOOST_CHECK_EQUAL(InvitationsWanted(197, 20, 3), 20);
    BOOST_CHECK_EQUAL(InvitationsWanted(190, 100, -5), 100);
    BOOST_CHECK_EQUAL(InvitationsWanted(0, 500, 0), 2000);
    BOOST_CHECK_EQUAL(InvitationsWanted(0, 2'000'000'000, 0), 2000);
}

BOOST_AUTO_TEST_CASE(one_user_is_invited_once_for_each_kind)
{
    AddUser(identity, 1);
    const auto invitations{Invitations()};
    BOOST_REQUIRE_EQUAL(invitations.size(), 2U);
    // Water first, then the exchange rate.
    BOOST_CHECK_EQUAL(invitations[0].measurement_type, 0x02);
    BOOST_CHECK_EQUAL(invitations[1].measurement_type, 0x03);
    for (const auto& i : invitations) {
        BOOST_CHECK(i.IsValid());
        BOOST_CHECK(i.invited_user.GetPubKey() == Key(1));
        BOOST_CHECK_EQUAL(i.currency_code, "USD"); // the national currency of OUSD
        BOOST_CHECK_EQUAL(i.created_at, NOW);
        BOOST_CHECK_EQUAL(i.expires_at, NOW + 72 * HOUR);
        BOOST_CHECK_EQUAL(i.block_height, 102);
        BOOST_CHECK(i.signature.empty());
    }
    BOOST_CHECK(invitations[0].invite_id != invitations[1].invite_id);
    // Nobody eligible: nothing. No block before: nothing.
    BOOST_CHECK(Invitations(102, PREVIOUS, NOW + 2 * YEAR).empty()); // the verification ran out
    BOOST_CHECK(Invitations(102, PREVIOUS, 0).empty());
}

BOOST_AUTO_TEST_CASE(each_currency_has_its_own_draws_in_order)
{
    AddUser(identity, 1, "USA:OUSD");
    AddUser(identity, 2, "MEX:OMXN");
    AddUser(identity, 3, "FRA:OEUR");
    AddUser(identity, 4, "FRA:OEUR");
    AddUser(identity, 5, "XXX:GOLD");   // not an O currency with a national currency: no draw
    AddUser(identity, 6, "XXX:OLONG");
    const auto invitations{Invitations()};
    BOOST_REQUIRE_EQUAL(invitations.size(), 8U);
    std::vector<std::string> order;
    for (const auto& i : invitations) order.push_back(i.currency_code + (i.measurement_type == 0x02 ? "/water" : "/rate"));
    const std::vector<std::string> expected{"EUR/water", "EUR/water", "EUR/rate", "EUR/rate", "MXN/water", "MXN/rate", "USD/water", "USD/rate"};
    BOOST_CHECK_EQUAL_COLLECTIONS(order.begin(), order.end(), expected.begin(), expected.end());
    // Each is invited in the currency of their birth, nowhere else.
    for (const auto& i : invitations) {
        const CPubKey user{i.invited_user.GetPubKey()};
        if (i.currency_code == "USD") BOOST_CHECK(user == Key(1));
        if (i.currency_code == "MXN") BOOST_CHECK(user == Key(2));
        if (i.currency_code == "EUR") BOOST_CHECK(user == Key(3) || user == Key(4));
    }
    // Every invitation has its own identifier.
    std::set<uint256> ids;
    for (const auto& i : invitations) ids.insert(i.invite_id);
    BOOST_CHECK_EQUAL(ids.size(), 8U);
}

BOOST_AUTO_TEST_CASE(a_draw_invites_at_most_fifty_and_nobody_twice)
{
    for (int n = 1; n <= 60; ++n) AddUser(identity, n);
    const auto invitations{Invitations()};
    BOOST_CHECK_EQUAL(Count(invitations, 0x02, "USD"), 50);
    BOOST_CHECK_EQUAL(Count(invitations, 0x03, "USD"), 50);
    std::set<CPubKey> water, rate;
    for (const auto& i : invitations) (i.measurement_type == 0x02 ? water : rate).insert(i.invited_user.GetPubKey());
    BOOST_CHECK_EQUAL(water.size(), 50U);
    BOOST_CHECK_EQUAL(rate.size(), 50U);
    BOOST_CHECK(water != rate); // two draws, not one
}

// Invitations go out until the day's number is reached.
BOOST_AUTO_TEST_CASE(nothing_is_sent_once_the_number_of_the_day_is_reached)
{
    for (int n = 1; n <= 10; ++n) AddUser(identity, n);
    // 198 water prices in the day: 2 missing, 4 invitations at one answer for two.
    for (int n = 1; n <= 198; ++n) AddWater(measurements, n, NOW - HOUR);
    AddWater(measurements, 1000, NOW - 25 * HOUR);          // older than the day: not counted
    AddWater(measurements, 1001, NOW - HOUR, "MXN");        // another currency: not counted
    auto invitations{Invitations()};
    BOOST_CHECK_EQUAL(Count(invitations, 0x02, "USD"), 4);
    BOOST_CHECK_EQUAL(Count(invitations, 0x03, "USD"), 10); // no rate stored: everybody
    // 199: 1 missing, 2 invitations.
    AddWater(measurements, 199, NOW - 2 * HOUR);
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x02, "USD"), 2);
    // 200: reached.
    AddWater(measurements, 200, NOW - 3 * HOUR);
    invitations = Invitations();
    BOOST_CHECK_EQUAL(Count(invitations, 0x02, "USD"), 0);
    BOOST_CHECK_EQUAL(Count(invitations, 0x03, "USD"), 10);
    // A day later the measurements are out of the window: everybody again.
    BOOST_CHECK_EQUAL(Count(Invitations(102, PREVIOUS, NOW + 26 * HOUR), 0x02, "USD"), 10);
    // The exchange rates are counted on their own.
    for (int n = 1; n <= 200; ++n) AddRate(measurements, n, NOW - HOUR);
    BOOST_CHECK(Invitations().empty());
}

// The block's number is shared equally between the draws.
BOOST_AUTO_TEST_CASE(a_block_carries_at_most_a_thousand)
{
    const auto pool{Keys(1, 40)};
    const auto draws_for{[&](int currencies) {
        std::vector<InvitationDraw> draws;
        for (int c = 0; c < currencies; ++c) {
            const std::string code{std::string{"O"} + static_cast<char>('A' + c / 676 % 26) + static_cast<char>('A' + c / 26 % 26) + static_cast<char>('A' + c % 26)};
            draws.push_back({code, MeasurementType::WATER_PRICE, pool, 0});
            draws.push_back({code, MeasurementType::EXCHANGE_RATE, pool, 0});
        }
        return draws;
    }};
    // 10 currencies, 20 draws: 1000 / 20 = 50 each, 40 in the pool: 40 each.
    BOOST_CHECK_EQUAL(DrawBlockInvitations(draws_for(10), PREVIOUS, NOW, 102).size(), 800U);
    // 30 currencies, 60 draws: 1000 / 60 = 16 each.
    const auto sixty{DrawBlockInvitations(draws_for(30), PREVIOUS, NOW, 102)};
    BOOST_CHECK_EQUAL(sixty.size(), 960U);
    BOOST_CHECK_EQUAL(Count(sixty, 0x02, "AAA"), 16);
    BOOST_CHECK_EQUAL(Count(sixty, 0x03, "ABD"), 16);
    // 600 currencies, 1,200 draws: one each, and the block stops at a thousand.
    const auto many{DrawBlockInvitations(draws_for(600), PREVIOUS, NOW, 102)};
    BOOST_CHECK_EQUAL(many.size(), 1000U);
    BOOST_CHECK_EQUAL(Count(many, 0x02, "AAA"), 1);
    // A draw that asks for nothing takes no share. 13 currencies, 26 draws:
    // 1000 / 26 = 38 each, 988. One has its number: 25 ask, 1000 / 25 = 40 each.
    auto thirteen{draws_for(13)};
    BOOST_CHECK_EQUAL(DrawBlockInvitations(thirteen, PREVIOUS, NOW, 102).size(), 26U * 38U);
    thirteen[0].measurements_in_window = 200;
    BOOST_CHECK_EQUAL(DrawBlockInvitations(thirteen, PREVIOUS, NOW, 102).size(), 25U * 40U);
}

// What every node must find the same.
BOOST_AUTO_TEST_CASE(the_same_state_gives_the_same_invitations)
{
    OConsensus::CIdentityUserDB other{1 << 20, true, false};
    for (int n = 1; n <= 80; ++n) AddUser(identity, n, n % 3 == 0 ? "MEX:OMXN" : "USA:OUSD");
    for (int n = 80; n >= 1; --n) AddUser(other, n, n % 3 == 0 ? "MEX:OMXN" : "USA:OUSD");
    const auto invitations{Invitations()};
    BOOST_CHECK_EQUAL(invitations.size(), 26U * 2 + 50U * 2);
    BOOST_CHECK(Fingerprint(invitations) == Fingerprint(BlockInvitations(other, measurements, PREVIOUS, NOW, 102, /*min_pool=*/1)));
    BOOST_CHECK(Fingerprint(invitations) == Fingerprint(Invitations()));
    // Another block before, another height: other people, other identifiers.
    BOOST_CHECK(Fingerprint(invitations) != Fingerprint(Invitations(102, uint256{10})));
    BOOST_CHECK(Fingerprint(invitations) != Fingerprint(Invitations(103)));
    // The draws given in another order, or one given twice: the same block.
    std::vector<InvitationDraw> draws{
        {"OUSD", MeasurementType::EXCHANGE_RATE, Keys(1, 9), 0},
        {"OMXN", MeasurementType::WATER_PRICE, Keys(20, 29), 0},
        {"OUSD", MeasurementType::WATER_PRICE, Keys(1, 9), 0},
    };
    const auto in_order{DrawBlockInvitations(draws, PREVIOUS, NOW, 102)};
    std::reverse(draws.begin(), draws.end());
    BOOST_CHECK(Fingerprint(in_order) == Fingerprint(DrawBlockInvitations(draws, PREVIOUS, NOW, 102)));
    draws.push_back(draws[0]);
    BOOST_CHECK(Fingerprint(in_order) == Fingerprint(DrawBlockInvitations(draws, PREVIOUS, NOW, 102)));
    BOOST_CHECK_EQUAL(in_order.size(), 28U);

    // The invitations are part of what nodes agree on: a change of the draw, of
    // the order, of the identifier or of the message changes this number, and
    // is a change of the rules of the chain. (Read from this code, not computed
    // apart from it: it guards against a silent change.)
    BOOST_CHECK_EQUAL(Fingerprint(invitations).GetHex(), "7dd9f8e89c6a36704aaadc76e339a1f05a15d1bf37e9c97201b27c477df4044e");
}

BOOST_AUTO_TEST_CASE(the_pools_by_currency_are_the_pool_of_each_currency)
{
    for (int n = 1; n <= 30; ++n) AddUser(identity, n, n % 2 ? "USA:OUSD" : "MEX:OMXN");
    AddUser(identity, 31, "USA:OUSD", NOW - 1); // ran out
    AddUser(identity, 32, "USA:OUSD", NOW + YEAR, BrightIDStatus::UNVERIFIED);
    AddUser(identity, 33, "USA:OUSD", NOW + YEAR, BrightIDStatus::VERIFIED, /*active=*/false);
    AddUser(identity, 34, "USA:");               // no currency
    const auto pools{EligibleMeasurersByCurrency(identity, NOW)};
    BOOST_CHECK_EQUAL(pools.size(), 2U);
    BOOST_CHECK(pools.at("OUSD") == EligibleMeasurers(identity, "OUSD", NOW));
    BOOST_CHECK(pools.at("OMXN") == EligibleMeasurers(identity, "OMXN", NOW));
    BOOST_CHECK_EQUAL(pools.at("OUSD").size(), 15U);
}

BOOST_AUTO_TEST_CASE(the_outputs_of_the_reward_transaction)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    const auto invitations{Invitations()};
    const auto outputs{InvitationOutputs(invitations)};
    BOOST_REQUIRE_EQUAL(outputs.size(), 6U);
    for (size_t i = 0; i < outputs.size(); ++i) {
        BOOST_CHECK_EQUAL(outputs[i].nValue, 0);
        BOOST_CHECK(outputs[i].scriptPubKey.IsUnspendable());
        BOOST_CHECK(outputs[i].scriptPubKey == invitations[i].ToScript());
        BOOST_CHECK_LE(static_cast<int64_t>(4 * ::GetSerializeSize(outputs[i])), INVITATION_OUTPUT_MAX_WEIGHT);
    }
    // Read back from a reward transaction, among the miner's output and a commitment.
    const CBlock block{BlockWith(outputs)};
    BOOST_CHECK(ReadInvitationOutputs(*block.vtx[0]) == outputs);
    BOOST_CHECK(ReadInvitationOutputs(*BlockWith({}).vtx[0]).empty());
}

// The check a block goes through, against the databases of the node.
BOOST_AUTO_TEST_CASE(a_block_is_refused_unless_it_carries_exactly_its_invitations)
{
    auto previous_identity{std::move(OConsensus::g_brightid_db)};
    auto previous_measurements{std::move(g_measurement_db)};
    OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, true, false);
    g_measurement_db = std::make_unique<CMeasurementDB>(1 << 20, true, false);
    for (int n = 1; n <= 3; ++n) AddUser(*OConsensus::g_brightid_db, n);

    const auto verdict{[](const std::vector<CTxOut>& outputs, bool recompute = true) {
        BlockValidationState state;
        const bool ok{CheckBlockInvitations(BlockWith(outputs), PREVIOUS, NOW, 102, /*min_pool=*/1, recompute, state)};
        BOOST_CHECK_EQUAL(ok, state.IsValid());
        return ok ? std::string{"accepted"} : state.GetRejectReason();
    }};
    const std::vector<CTxOut> right{ExpectedInvitationOutputs(PREVIOUS, NOW, 102, /*min_pool=*/1)};
    BOOST_REQUIRE_EQUAL(right.size(), 6U);
    BOOST_CHECK_EQUAL(verdict(right), "accepted");

    const std::string refused{"bad-o-invitations-mismatch"};
    BOOST_CHECK_EQUAL(verdict({}), refused);                                              // none
    BOOST_CHECK_EQUAL(verdict({right.begin(), right.end() - 1}), refused);                // one missing
    auto twice{right};
    twice.push_back(right[0]);
    BOOST_CHECK_EQUAL(verdict(twice), refused);                                           // one more
    auto swapped{right};
    std::swap(swapped[0], swapped[1]);
    BOOST_CHECK_EQUAL(verdict(swapped), refused);                                         // another order
    auto paid{right};
    paid[2].nValue = 1;
    BOOST_CHECK_EQUAL(verdict(paid), refused);                                            // an invitation that holds coins
    // Somebody the draw did not pick, invited by the miner.
    CMeasurementInviteData friend_of_the_miner;
    BOOST_REQUIRE(CMeasurementInviteData::FromScript(right[0].scriptPubKey, friend_of_the_miner));
    friend_of_the_miner.invited_user = Key(99);
    auto with_friend{right};
    with_friend[0].scriptPubKey = friend_of_the_miner.ToScript();
    BOOST_CHECK_EQUAL(verdict(with_friend), refused);
    // The invitations of another block.
    BOOST_CHECK_EQUAL(verdict(ExpectedInvitationOutputs(uint256{10}, NOW, 102, /*min_pool=*/1)), refused);
    BOOST_CHECK_EQUAL(verdict(ExpectedInvitationOutputs(PREVIOUS, NOW, 103, /*min_pool=*/1)), refused);

    // A block this node has already applied is not checked again.
    BOOST_CHECK_EQUAL(verdict({}, /*recompute=*/false), "accepted");
    // A block with no reward transaction.
    BlockValidationState state;
    BOOST_CHECK(!CheckBlockInvitations(CBlock{}, PREVIOUS, NOW, 102, /*min_pool=*/1, true, state));
    BOOST_CHECK_EQUAL(state.GetRejectReason(), refused);

    // Nobody eligible: a block must carry none.
    OConsensus::g_brightid_db = std::make_unique<OConsensus::CIdentityUserDB>(1 << 20, true, false);
    BOOST_CHECK_EQUAL(verdict({}), "accepted");
    BOOST_CHECK_EQUAL(verdict(right), refused);

    OConsensus::g_brightid_db = std::move(previous_identity);
    g_measurement_db = std::move(previous_measurements);
}

// ---------------------------------------------------------------------------
// The table of users is read once, and again only after a user changed.
//
// Before: every pool of a block read the whole table (the miner three times
// for one block: when it builds the block, tests it and adds it), and the
// recipients of a mint read it once more per stable currency (independent
// review of 14 December 2026).
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(the_table_of_users_is_read_once_until_a_user_changes)
{
    for (int n = 1; n <= 30; ++n) AddUser(identity, n, n % 3 == 0 ? "MEX:OMXN" : "USA:OUSD");
    const auto read_since{[&](uint64_t start) { return identity.UserTableScansForTesting() - start; }};
    const auto dollar_pool{[&] { return EligibleMeasurersByCurrency(identity, NOW)["OUSD"]; }};

    // The pools of a block three times, the pool of one currency, and the users of two currencies for a mint.
    uint64_t start{identity.UserTableScansForTesting()};
    const auto pools{EligibleMeasurersByCurrency(identity, NOW)};
    BOOST_CHECK(EligibleMeasurersByCurrency(identity, NOW) == pools);
    BOOST_CHECK(EligibleMeasurersByCurrency(identity, NOW) == pools);
    const auto one_pool{EligibleMeasurers(identity, "OUSD", NOW)};
    const auto dollars{identity.FindUsersByBirthCurrency("OUSD")};
    const auto pesos{identity.FindUsersByBirthCurrency("OMXN")};
    BOOST_CHECK_MESSAGE(read_since(start) <= 1, "the table of users was read " << read_since(start) << " times for six questions, not once");
    BOOST_CHECK_EQUAL(pools.at("OUSD").size(), 20U);
    BOOST_CHECK_EQUAL(pools.at("OMXN").size(), 10U);
    BOOST_CHECK(one_pool == pools.at("OUSD"));

    // What is answered is what the table holds, in the order of the table (the draw of a mint starts from that order).
    std::vector<CPubKey> dollars_in_table, pesos_in_table;
    for (const auto& [user_key, user] : identity.GetAllUsers()) {
        if (!user.IsVerified() || !user.is_active) continue;
        const auto linked{identity.GetOAddress(user_key)};
        if (!linked) continue;
        const std::vector<unsigned char> bytes{ParseHex(*linked)};
        const CPubKey key{bytes.begin(), bytes.end()};
        if (user.context_id == "USA:OUSD") dollars_in_table.push_back(key);
        if (user.context_id == "MEX:OMXN") pesos_in_table.push_back(key);
    }
    BOOST_CHECK(dollars == dollars_in_table);
    BOOST_CHECK(pesos == pesos_in_table);
    BOOST_CHECK(identity.FindUsersByBirthCurrency("OEUR").empty());

    // Writing the journal of a block or the status of a currency changes no user: nothing is read again.
    start = identity.UserTableScansForTesting();
    BOOST_REQUIRE(identity.WriteBlockJournal(uint256{5}, {0x00}));
    BOOST_REQUIRE(identity.WriteCurrencyStatus("OUSD", {0x01}));
    BOOST_REQUIRE(identity.EraseCurrencyStatus("OUSD"));
    BOOST_REQUIRE(identity.EraseBlockJournal(uint256{5}));
    BOOST_CHECK(EligibleMeasurersByCurrency(identity, NOW) == pools);
    BOOST_CHECK(identity.FindUsersByBirthCurrency("OUSD") == dollars);
    BOOST_CHECK_MESSAGE(read_since(start) == 0, "the table of users was read again (" << read_since(start) << " times) though no user changed");

    // Every way a user changes is seen at once, by the pools and by the users of a mint.
    const auto seen{[&](size_t expected, const std::string& after) {
        BOOST_CHECK_MESSAGE(dollar_pool().size() == expected, "the pool has " << dollar_pool().size() << " users, not " << expected << ", after " << after);
        const size_t for_mint{identity.FindUsersByBirthCurrency("OUSD").size()};
        BOOST_CHECK_MESSAGE(for_mint == expected, "a mint would see " << for_mint << " users, not " << expected << ", after " << after);
    }};
    seen(20, "nothing");
    AddUser(identity, 101); // a new user, and its key
    seen(21, "a new user");
    auto user1{*identity.ReadUser("p:user1")};
    user1.is_active = false;
    BOOST_REQUIRE(identity.WriteUser("p:user1", user1));
    seen(20, "a user written as not active");
    BOOST_REQUIRE(identity.UnlinkAddresses("p:user2"));
    seen(19, "a key unlinked");
    BOOST_REQUIRE(identity.LinkAddresses("p:user2", HexStr(Key(2))));
    seen(20, "a key linked");
    BOOST_REQUIRE(identity.EraseUser("p:user4"));
    seen(19, "a user erased");
    auto user5{*identity.ReadUser("p:user5")};
    user5.status = BrightIDStatus::EXPIRED;
    BOOST_REQUIRE(identity.BatchWriteUsers({{"p:user5", user5}}));
    seen(18, "a user written in a batch");
    BOOST_REQUIRE(identity.BatchEraseUsers({"p:user7"}));
    seen(17, "a user erased in a batch");
    BOOST_REQUIRE(identity.UpdateUserStatus("p:user8", BrightIDStatus::FAILED));
    seen(16, "a status updated");

    // A time at which fewer verifications run: asked of the same reading, answered for that time.
    AddUser(identity, 102, "USA:OUSD", /*expires=*/NOW + HOUR);
    start = identity.UserTableScansForTesting();
    BOOST_CHECK_EQUAL(EligibleMeasurersByCurrency(identity, NOW)["OUSD"].size(), 17U);
    BOOST_CHECK_EQUAL(EligibleMeasurersByCurrency(identity, NOW + HOUR + 1)["OUSD"].size(), 16U);
    BOOST_CHECK_MESSAGE(read_since(start) <= 1, "the table of users was read " << read_since(start) << " times for two times of block, not once");
}

// The users a mint chooses its recipients from are sorted by birth currency
// once, whatever the number of currencies asked, and again only after a user
// changed. (A mint asks once per stable currency, for each unstable currency.)
BOOST_AUTO_TEST_CASE(the_users_of_a_mint_are_sorted_by_currency_once)
{
    for (int n = 1; n <= 30; ++n) AddUser(identity, n, n % 3 == 0 ? "MEX:OMXN" : "USA:OUSD");
    const uint64_t start{identity.UserIndexBuildsForTesting()};
    for (int round = 0; round < 5; ++round) {
        BOOST_CHECK_EQUAL(identity.FindUsersByBirthCurrency("OUSD").size(), 20U);
        BOOST_CHECK_EQUAL(identity.FindUsersByBirthCurrency("OMXN").size(), 10U);
        BOOST_CHECK(identity.FindUsersByBirthCurrency("OEUR").empty());
    }
    uint64_t sorted{identity.UserIndexBuildsForTesting() - start};
    BOOST_CHECK_MESSAGE(sorted == 1, "the users were sorted by currency " << sorted << " times for fifteen questions, not once");

    AddUser(identity, 101);
    BOOST_CHECK_EQUAL(identity.FindUsersByBirthCurrency("OUSD").size(), 21U);
    BOOST_CHECK_EQUAL(identity.FindUsersByBirthCurrency("OMXN").size(), 10U);
    sorted = identity.UserIndexBuildsForTesting() - start;
    BOOST_CHECK_MESSAGE(sorted == 2, "the users were sorted by currency " << sorted << " times in all after one user was added, not twice");
}

// The invitations already out and still answerable are subtracted from what a
// draw asks for (decided 13 December 2026). Open: it has not served, and it
// was made in the last 72 hours, the longest time to answer.
//
// Before: while measurements were missing, each block asked again for the whole gap.
BOOST_AUTO_TEST_CASE(the_invitations_still_open_are_subtracted)
{
    const auto water{MeasurementType::WATER_PRICE};
    for (int n = 1; n <= 60; ++n) AddUser(identity, n);
    // 190 water prices in the day, 10 missing: 20 invitations at one answer for two.
    for (int n = 1; n <= 190; ++n) AddWater(measurements, n, NOW - HOUR);
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x02, "USD"), 20);
    // 15 are out, made 30 hours ago (older than the day over which the share is measured): 5 to send.
    for (int n = 1; n <= 15; ++n) AddInvite(measurements, n, NOW - 30 * HOUR, water, "USD", /*open=*/true);
    const int sent{Count(Invitations(), 0x02, "USD")};
    BOOST_CHECK_MESSAGE(sent == 5, "20 invitations wanted and 15 still open: " << sent << " sent, not 5");

    // Not subtracted: the ones that have served, those of the other kind, those of another currency.
    for (int n = 100; n < 130; ++n) AddInvite(measurements, n, NOW - 30 * HOUR);
    for (int n = 1; n <= 10; ++n) {
        AddInvite(measurements, n, NOW - 30 * HOUR, MeasurementType::EXCHANGE_RATE, "USD", /*open=*/true);
        AddInvite(measurements, n, NOW - 30 * HOUR, water, "MXN", /*open=*/true);
    }
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x02, "USD"), 5);
    // The 72nd hour is the last: one made 72 hours ago is still out, one made a second earlier is not.
    AddInvite(measurements, 200, NOW - 72 * HOUR, water, "USD", /*open=*/true);
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x02, "USD"), 4);
    AddInvite(measurements, 201, NOW - 72 * HOUR - 1, water, "USD", /*open=*/true);
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x02, "USD"), 4);
    // One of them serves: it is no longer out.
    BOOST_REQUIRE(measurements.MarkInviteUsed(Id("inviteUSD0", 1)));
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x02, "USD"), 5);
    // As many out as wanted, or more: nothing is sent.
    for (int n = 300; n < 305; ++n) AddInvite(measurements, n, NOW - 30 * HOUR, water, "USD", /*open=*/true);
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x02, "USD"), 0);
    for (int n = 305; n < 330; ++n) AddInvite(measurements, n, NOW - 30 * HOUR, water, "USD", /*open=*/true);
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x02, "USD"), 0);
    // The exchange rate draw has its own: nothing stored, 400 wanted, 10 out, and the draw's 50 at most.
    BOOST_CHECK_EQUAL(Count(Invitations(), 0x03, "USD"), 50);
}

// ---------------------------------------------------------------------------
// The share of invitations answered is measured on invitations whose time to
// answer is over: those made in the day that ended 72 hours before the block
// before. Of those, how many served.
//
// Before: the measurements of the last 24 hours were set against the
// invitations made in the same 24 hours. An invitation just sent had had no
// time to be answered, so from the second block of a day the share fell to
// its floor and every draw sent all it could (independent review of
// 13 December 2026; decided on 13 and 14 December).
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(the_share_is_measured_on_invitations_whose_time_to_answer_is_over)
{
    const auto water{MeasurementType::WATER_PRICE};
    for (int n = 1; n <= 60; ++n) AddUser(identity, n);
    const auto sent{[&](CMeasurementDB& db, uint8_t kind = 0x02) { return Count(BlockInvitations(identity, db, PREVIOUS, NOW, 102, /*min_pool=*/1), kind, "USD"); }};

    // The flaw: 2 water prices in the day, and 400 invitations sent an hour ago that nobody has
    // had time to answer. One answer for two is assumed, 396 are wanted, 400 are out: nothing more.
    {
        CMeasurementDB db{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
        for (int n = 1; n <= 2; ++n) AddWater(db, n, NOW - HOUR);
        for (int n = 1; n <= 400; ++n) AddInvite(db, n, NOW - HOUR, water, "USD", /*open=*/true);
        BOOST_CHECK_MESSAGE(sent(db) == 0, sent(db) << " invitations sent when 400 just sent are still out for 396 wanted, not 0");
    }

    // Measured: of 100 invitations whose time is over, 25 served. 10 water prices missing: 40 to send.
    {
        CMeasurementDB db{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
        for (int n = 1; n <= 190; ++n) AddWater(db, n, NOW - HOUR);
        for (int n = 1; n <= 100; ++n) AddInvite(db, n, NOW - 80 * HOUR, water, "USD", /*open=*/n > 25);
        BOOST_CHECK_MESSAGE(sent(db) == 40, "one answer for four on the invitations whose time is over, 10 missing: " << sent(db) << " sent, not 40");

        // The window is the day that ended 72 hours before: from 96 hours before, to one second before 72.
        // Served ones made exactly 72 hours before are not in it (they could still be answered at that second)...
        for (int n = 1; n <= 100; ++n) AddInvite(db, 1000 + n, NOW - 72 * HOUR);
        BOOST_CHECK_MESSAGE(sent(db) == 40, "invitations made exactly 72 hours before count as over: " << sent(db) << " sent, not 40");
        // ...one second earlier they are: 125 served of 200, 16 to send.
        for (int n = 1; n <= 100; ++n) AddInvite(db, 2000 + n, NOW - 72 * HOUR - 1);
        BOOST_CHECK_MESSAGE(sent(db) == 16, "125 served of 200: " << sent(db) << " sent, not 16");
        // The first second of the window counts: 100 more that did not serve, 125 of 300, 24 to send.
        for (int n = 1; n <= 100; ++n) AddInvite(db, 3000 + n, NOW - 96 * HOUR, water, "USD", /*open=*/true);
        BOOST_CHECK_MESSAGE(sent(db) == 24, "125 served of 300: " << sent(db) << " sent, not 24");
        // One second before it does not.
        for (int n = 1; n <= 100; ++n) AddInvite(db, 4000 + n, NOW - 96 * HOUR - 1, water, "USD", /*open=*/true);
        BOOST_CHECK_MESSAGE(sent(db) == 24, "invitations older than the window count: " << sent(db) << " sent, not 24");
        // Neither do the other kind and another currency.
        for (int n = 1; n <= 100; ++n) {
            AddInvite(db, n, NOW - 80 * HOUR, MeasurementType::EXCHANGE_RATE, "USD", /*open=*/true);
            AddInvite(db, n, NOW - 80 * HOUR, water, "MXN", /*open=*/true);
        }
        BOOST_CHECK_EQUAL(sent(db), 24);

        // The exchange rate draw is sized by its own counts: 190 rates in the day; of its invitations
        // whose time is over (the 100 above, which did not serve, and 60 more of which 20 served),
        // 20 served of 160: one for eight, 80 wanted, and 50 at most in a draw.
        for (int n = 1; n <= 190; ++n) AddRate(db, n, NOW - HOUR);
        for (int n = 1; n <= 60; ++n) AddInvite(db, 5000 + n, NOW - 80 * HOUR, MeasurementType::EXCHANGE_RATE, "USD", /*open=*/n > 20);
        BOOST_CHECK_MESSAGE(sent(db, 0x03) == 50, "exchange rates: " << sent(db, 0x03) << " sent, not 50");
        BOOST_CHECK_EQUAL(sent(db), 24);
    }
    {
        // The same with only its own 60: 20 served of 60, one for three, 10 missing: 30 to send.
        CMeasurementDB db{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
        for (int n = 1; n <= 190; ++n) AddRate(db, n, NOW - HOUR);
        for (int n = 1; n <= 60; ++n) AddInvite(db, n, NOW - 80 * HOUR, MeasurementType::EXCHANGE_RATE, "USD", /*open=*/n > 20);
        BOOST_CHECK_MESSAGE(sent(db, 0x03) == 30, "exchange rates, 20 served of 60: " << sent(db, 0x03) << " sent, not 30");
    }

    // The floor is one answer for ten: 2 served of 100, 4 missing: 40 to send. (At one for a hundred,
    // or with no floor, it would be 200, and 50 sent, the most of a draw.)
    {
        CMeasurementDB db{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
        for (int n = 1; n <= 196; ++n) AddWater(db, n, NOW - HOUR);
        for (int n = 1; n <= 100; ++n) AddInvite(db, n, NOW - 80 * HOUR, water, "USD", /*open=*/n > 2);
        BOOST_CHECK_MESSAGE(sent(db) == 40, "2 served of 100 and 4 missing: " << sent(db) << " sent, not 40");
    }

    // Under 20 invitations whose time is over, nothing is measured: one answer for two. 3 missing: 6.
    // With the twentieth, none having served: the floor, 30.
    {
        CMeasurementDB db{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
        for (int n = 1; n <= 197; ++n) AddWater(db, n, NOW - HOUR);
        for (int n = 1; n <= 19; ++n) AddInvite(db, n, NOW - 80 * HOUR, water, "USD", /*open=*/true);
        BOOST_CHECK_EQUAL(sent(db), 6);
        AddInvite(db, 20, NOW - 80 * HOUR, water, "USD", /*open=*/true);
        BOOST_CHECK_MESSAGE(sent(db) == 30, "20 invitations whose time is over, none served, 3 missing: " << sent(db) << " sent, not 30");
    }

    // The counts are read from the index: no record of a measurement is read and decoded for them.
    {
        CMeasurementDB db{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
        for (int n = 1; n <= 190; ++n) AddWater(db, n, NOW - HOUR);
        for (int n = 1; n <= 190; ++n) AddRate(db, n, NOW - HOUR);
        const uint64_t before{db.RangeRecordsRead()};
        BOOST_CHECK_EQUAL(sent(db), 20);
        BOOST_CHECK_MESSAGE(db.RangeRecordsRead() == before, db.RangeRecordsRead() - before << " records of measurements were read to count them");
    }
}

// ---------------------------------------------------------------------------
// A currency is invited to measure only from a minimum number of eligible
// users: 100 on the main network, 10 on the test networks (decided 15 December
// 2026). Under it nobody is invited, for either kind of measurement.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(a_currency_under_the_minimum_pool_is_not_invited)
{
    CMeasurementDB db{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
    //! How many water price and exchange rate invitations a block sends for a currency.
    const auto sent{[&](int min_pool, const std::string& fiat = "USD") {
        const auto all{BlockInvitations(identity, db, PREVIOUS, NOW, 102, min_pool)};
        return std::pair<int, int>{Count(all, 0x02, fiat), Count(all, 0x03, fiat)};
    }};
    const std::pair<int, int> nobody{0, 0};
    const auto each{[](int n) { return std::pair<int, int>{n, n}; }};

    // Nine eligible users: under a minimum of 10 nobody is invited; with a minimum of 9 all nine are
    // (a draw takes nobody twice, so nine at most).
    for (int n = 1; n <= 9; ++n) AddUser(identity, n);
    BOOST_CHECK(sent(10) == nobody);
    BOOST_CHECK(sent(9) == each(9));
    BOOST_CHECK(sent(1) == each(9));

    // Only eligible users count: not one whose verification has run out, not one who is not
    // active, not one born in another currency.
    AddUser(identity, 20, "USA:OUSD", /*expires=*/NOW - 1);
    AddUser(identity, 21, "USA:OUSD", NOW + YEAR, BrightIDStatus::VERIFIED, /*active=*/false);
    AddUser(identity, 22, "FRA:OEUR");
    BOOST_CHECK(sent(10) == nobody);
    // The other currency has one user: under the minimum too, invited when the minimum is 1.
    BOOST_CHECK(sent(10, "EUR") == nobody);
    BOOST_CHECK(sent(2, "EUR") == nobody);
    BOOST_CHECK(sent(1, "EUR") == each(1));
    BOOST_CHECK(sent(0, "EUR") == each(1));   // a minimum under 1 is read as 1
    BOOST_CHECK(sent(-7, "EUR") == each(1));

    // The tenth eligible user: the currency is invited, the other still is not.
    AddUser(identity, 10);
    BOOST_CHECK(sent(10) == each(10));
    BOOST_CHECK(sent(11) == nobody);
    BOOST_CHECK(sent(10, "EUR") == nobody);

    // The minimum of the main network: 99 are not enough, 100 are (50 at most in a draw).
    for (int n = 101; n <= 189; ++n) AddUser(identity, n);
    BOOST_CHECK(sent(100) == nobody);
    AddUser(identity, 190);
    BOOST_CHECK(sent(100) == each(50));
}

// The minimum of each network.
BOOST_AUTO_TEST_CASE(the_minimum_pool_of_each_network)
{
    const auto minimum{[](const ArgsManager& args, ChainType chain) { return CreateChainParams(args, chain)->GetConsensus().o_min_measurer_pool; }};
    const ArgsManager none;
    BOOST_CHECK_EQUAL(minimum(none, ChainType::MAIN), 100);
    BOOST_CHECK_EQUAL(minimum(none, ChainType::TESTNET), 10);
    BOOST_CHECK_EQUAL(minimum(none, ChainType::TESTNET4), 10);
    BOOST_CHECK_EQUAL(minimum(none, ChainType::SIGNET), 10);
    BOOST_CHECK_EQUAL(minimum(none, ChainType::REGTEST), 1);
    BOOST_CHECK_EQUAL(Consensus::Params{}.o_min_measurer_pool, 100); // a network that sets nothing has the strict one

    // The option changes the local regression network, and no other.
    ArgsManager three;
    three.ForceSetArg("-ominmeasurerpool", "3");
    BOOST_CHECK_EQUAL(minimum(three, ChainType::REGTEST), 3);
    BOOST_CHECK_EQUAL(minimum(three, ChainType::MAIN), 100);
    BOOST_CHECK_EQUAL(minimum(three, ChainType::TESTNET), 10);
    BOOST_CHECK_EQUAL(minimum(three, ChainType::TESTNET4), 10);
    BOOST_CHECK_EQUAL(minimum(three, ChainType::SIGNET), 10);
    for (const char* good : {"1", "1000000"}) {
        ArgsManager args;
        args.ForceSetArg("-ominmeasurerpool", good);
        BOOST_CHECK_EQUAL(minimum(args, ChainType::REGTEST), std::stoi(good));
    }
    for (const char* bad : {"0", "-5", "1000001"}) {
        ArgsManager args;
        args.ForceSetArg("-ominmeasurerpool", bad);
        BOOST_CHECK_THROW(CreateChainParams(args, ChainType::REGTEST), std::runtime_error);
    }
}

// ---------------------------------------------------------------------------
// Validators are drawn and invited by the block, as measurers are (issue #19,
// decided 15 and 16 December 2026): two for each measurement made by an
// invited person, from the eligible users of the currency, never the measurer.
// An invitation to validate says its kind: 0x12 an offline water price, 0x15
// an online one, 0x16 an exchange rate. The time to answer is the measurer's:
// 24 hours online, 72 hours offline.
//
// Before: a block invited nobody to validate. A measurement was stored as
// validated at once.
// ---------------------------------------------------------------------------
BOOST_AUTO_TEST_CASE(a_measurement_made_on_invitation_gets_two_validators)
{
    for (int n = 1; n <= 12; ++n) AddUser(identity, n);
    FillTheDay(measurements);
    // Measurements nobody was invited for (they name no invitation) wait for nobody.
    BOOST_REQUIRE_MESSAGE(Invitations().empty(), "the day's number is reached and no measurement waits: nothing to send");

    AddMeasuredWater(measurements, 1, NOW - HOUR, /*measurer=*/3);
    const auto sent{Invitations()};
    BOOST_REQUIRE_MESSAGE(sent.size() == 2, "a measurement waits for its validators: " << sent.size() << " invitations in the block, not 2");
    const auto pool{Keys(1, 12)};
    for (const auto& i : sent) {
        BOOST_CHECK_EQUAL(i.measurement_type, 0x15);
        BOOST_CHECK_EQUAL(i.currency_code, "USD");
        BOOST_CHECK(std::find(pool.begin(), pool.end(), i.invited_user.GetPubKey()) != pool.end());
        BOOST_CHECK_MESSAGE(i.invited_user.GetPubKey() != Key(3), "the measurer was drawn to validate their own measurement");
        BOOST_CHECK_EQUAL(i.created_at, NOW);
        BOOST_CHECK_EQUAL(i.expires_at, NOW + 24 * HOUR);
        BOOST_CHECK_EQUAL(i.block_height, 102);
        BOOST_CHECK(i.IsValid());
    }
    BOOST_CHECK_MESSAGE(sent[0].invited_user.GetPubKey() != sent[1].invited_user.GetPubKey(), "one person holds both seats");
    BOOST_CHECK(sent[0].invite_id != sent[1].invite_id);
}

BOOST_AUTO_TEST_CASE(the_measurer_is_never_drawn_to_validate)
{
    // Three users and one of them measured: the two others, whatever the block before.
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    FillTheDay(measurements);
    AddMeasuredRate(measurements, 1, NOW - HOUR, /*measurer=*/2);
    for (int block = 1; block <= 40; ++block) {
        const auto sent{Invitations(102, uint256{static_cast<uint8_t>(block)})};
        BOOST_REQUIRE_MESSAGE(sent.size() == 2, "block before " << block << ": " << sent.size() << " invitations, not 2");
        std::set<CPubKey> drawn;
        for (const auto& i : sent) {
            BOOST_CHECK_EQUAL(i.measurement_type, 0x16);
            drawn.insert(i.invited_user.GetPubKey());
        }
        BOOST_CHECK_MESSAGE((drawn == std::set<CPubKey>{Key(1), Key(3)}), "block before " << block << ": the validators are not the two who did not measure");
    }
}

BOOST_AUTO_TEST_CASE(the_kind_and_the_time_of_a_validation_follow_the_measurement)
{
    for (int n = 1; n <= 12; ++n) AddUser(identity, n);
    FillTheDay(measurements);
    // The measurement that has waited longest is served first.
    AddMeasuredWater(measurements, 1, NOW - 3 * HOUR, /*measurer=*/1, /*offline=*/true);
    AddMeasuredRate(measurements, 1, NOW - 2 * HOUR, /*measurer=*/2);
    AddMeasuredWater(measurements, 2, NOW - 1 * HOUR, /*measurer=*/3);
    const auto sent{Invitations()};
    BOOST_REQUIRE_MESSAGE(sent.size() == 6, "three measurements wait: " << sent.size() << " invitations, not 6");
    const std::vector<std::pair<uint8_t, int64_t>> expected{{0x12, 72 * HOUR}, {0x12, 72 * HOUR}, {0x16, 24 * HOUR}, {0x16, 24 * HOUR}, {0x15, 24 * HOUR}, {0x15, 24 * HOUR}};
    for (size_t n = 0; n < sent.size(); ++n) {
        BOOST_CHECK_MESSAGE(sent[n].measurement_type == expected[n].first, "invitation " << n << " is of kind " << int{sent[n].measurement_type});
        BOOST_CHECK_MESSAGE(sent[n].expires_at == NOW + expected[n].second, "invitation " << n << " ends " << (sent[n].expires_at - NOW) / HOUR << " hours after the block before");
    }
    BOOST_CHECK(sent[0].invited_user.GetPubKey() != Key(1) && sent[1].invited_user.GetPubKey() != Key(1));
    BOOST_CHECK(sent[2].invited_user.GetPubKey() != Key(2) && sent[3].invited_user.GetPubKey() != Key(2));
    BOOST_CHECK(sent[4].invited_user.GetPubKey() != Key(3) && sent[5].invited_user.GetPubKey() != Key(3));
}

BOOST_AUTO_TEST_CASE(validators_come_from_the_currency_of_the_measurement)
{
    for (int n = 1; n <= 12; ++n) AddUser(identity, n);
    for (int n = 21; n <= 23; ++n) AddUser(identity, n, "MEX:OMXN");
    FillTheDay(measurements);
    AddMeasuredWater(measurements, 1, NOW - 2 * HOUR, /*measurer=*/21, /*offline=*/false, "MXN");
    AddMeasuredWater(measurements, 2, NOW - 1 * HOUR, /*measurer=*/5);
    const auto of{[&](int min_pool, const std::string& currency) {
        std::vector<CPubKey> users;
        for (const auto& i : ValidationsOf(BlockInvitations(identity, measurements, PREVIOUS, NOW, 102, min_pool))) {
            if (i.currency_code == currency) users.push_back(i.invited_user.GetPubKey());
        }
        std::sort(users.begin(), users.end());
        return users;
    }};
    // The pesos are validated by the two others born in the peso, the dollars by people born in the dollar.
    auto pesos{Keys(22, 23)};
    std::sort(pesos.begin(), pesos.end());
    BOOST_CHECK_MESSAGE(of(1, "MXN") == pesos, "the validators of a price in pesos are not the two other users born in the peso");
    const auto dollars{of(1, "USD")};
    BOOST_REQUIRE_MESSAGE(dollars.size() == 2, dollars.size() << " validators for the price in dollars, not 2");
    const auto usd_pool{Keys(1, 12)};
    for (const CPubKey& user : dollars) BOOST_CHECK(user != Key(5) && std::find(usd_pool.begin(), usd_pool.end(), user) != usd_pool.end());
    // A currency under the minimum pool of the network invites nobody, to validate either: the measurement goes on waiting.
    BOOST_CHECK(of(10, "MXN").empty());
    BOOST_CHECK_EQUAL(of(10, "USD").size(), 2U);
}

BOOST_AUTO_TEST_CASE(validation_invitations_come_first_and_count_in_the_thousand)
{
    for (int n = 1; n <= 60; ++n) AddUser(identity, n);
    // Nothing measured in the day: each of the two draws sends its 50.
    BOOST_REQUIRE_EQUAL(Invitations().size(), 100U);
    // Three measurements wait: their six validators first, then the invitations to measure.
    for (int n = 1; n <= 3; ++n) AddMeasuredWater(measurements, n, NOW - 2 * HOUR + n, /*measurer=*/n);
    const auto few{Invitations()};
    BOOST_REQUIRE_MESSAGE(few.size() == 106, few.size() << " invitations, not 6 to validate and 100 to measure");
    for (size_t n = 0; n < few.size(); ++n) {
        BOOST_CHECK_MESSAGE(IsValidationKind(few[n].measurement_type) == (n < 6), "invitation " << n << " is of kind " << int{few[n].measurement_type});
    }
    BOOST_CHECK_EQUAL(Count(few, 0x02, "USD"), 50);
    BOOST_CHECK_EQUAL(Count(few, 0x03, "USD"), 50);
    // 490 wait: 980 invitations to validate. The 20 left of the block's thousand go to the water price draw:
    // the 487 exchange rates that wait are also the day's number of exchange rates, so that draw asks for nothing.
    for (int n = 4; n <= 490; ++n) AddMeasuredRate(measurements, n, NOW - 2 * HOUR + n, /*measurer=*/1 + n % 60);
    const auto many{Invitations()};
    BOOST_CHECK_EQUAL(ValidationsOf(many).size(), 980U);
    BOOST_CHECK_EQUAL(Count(many, 0x02, "USD"), 20);
    BOOST_CHECK_EQUAL(Count(many, 0x03, "USD"), 0);
    BOOST_CHECK_EQUAL(many.size(), 1000U);
    // 520 wait: the block's thousand go to the 500 that have waited longest, nobody is invited to measure.
    for (int n = 491; n <= 520; ++n) AddMeasuredRate(measurements, n, NOW - 2 * HOUR + n, /*measurer=*/1 + n % 60);
    const auto full{Invitations()};
    BOOST_CHECK_EQUAL(ValidationsOf(full).size(), 1000U);
    BOOST_CHECK_EQUAL(full.size(), 1000U);
}

BOOST_AUTO_TEST_CASE(the_same_state_gives_the_same_validators)
{
    for (int n = 1; n <= 30; ++n) AddUser(identity, n);
    FillTheDay(measurements);
    for (int n = 1; n <= 5; ++n) AddMeasuredWater(measurements, n, NOW - HOUR + n, /*measurer=*/n);
    const auto first{Invitations()};
    BOOST_REQUIRE_MESSAGE(first.size() == 10, first.size() << " invitations, not 10");
    BOOST_CHECK(Fingerprint(first) == Fingerprint(Invitations()));
    // A second node stored the same things in another order.
    OConsensus::CIdentityUserDB other_identity{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
    CMeasurementDB other_measurements{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
    for (int n = 5; n >= 1; --n) AddMeasuredWater(other_measurements, n, NOW - HOUR + n, /*measurer=*/n);
    FillTheDay(other_measurements);
    for (int n = 30; n >= 1; --n) AddUser(other_identity, n);
    BOOST_CHECK(Fingerprint(first) == Fingerprint(BlockInvitations(other_identity, other_measurements, PREVIOUS, NOW, 102, 1)));
    // Another block before, another height: other people (ten seats among 29 each time).
    BOOST_CHECK(Fingerprint(first) != Fingerprint(Invitations(102, uint256{7})));
    BOOST_CHECK(Fingerprint(first) != Fingerprint(Invitations(103)));
}

BOOST_AUTO_TEST_CASE(an_invitation_to_validate_names_its_measurement)
{
    for (int n = 1; n <= 12; ++n) AddUser(identity, n);
    FillTheDay(measurements);
    const uint256 measured{AddMeasuredWater(measurements, 1, NOW - HOUR, /*measurer=*/3)};
    const auto sent{Invitations()};
    BOOST_REQUIRE_EQUAL(sent.size(), 2U);
    for (const auto& i : sent) {
        BOOST_CHECK(i.measurement_id == measured);
        // As the reward transaction carries it, and as a node reads it back.
        CMeasurementInviteData read;
        BOOST_REQUIRE(CMeasurementInviteData::FromScript(i.ToScript(), read));
        BOOST_CHECK(read.measurement_id == measured);
        BOOST_CHECK(read.invite_id == i.invite_id && read.measurement_type == i.measurement_type && read.expires_at == i.expires_at);
        BOOST_CHECK(read.IsValid());
    }
    // The bytes of an invitation to measure are what they were; one to validate has the 32 of the measurement more.
    CMeasurementInviteData to_measure{sent[0]};
    to_measure.measurement_type = 0x02;
    to_measure.measurement_id.SetNull();
    BOOST_CHECK(to_measure.IsValid());
    BOOST_CHECK_EQUAL(GetSerializeSize(sent[0]), GetSerializeSize(to_measure) + 32);
    const CTxOut output{0, sent[0].ToScript()};
    BOOST_TEST_MESSAGE("an output that carries an invitation to validate: " << GetSerializeSize(output) << " bytes; to measure: " << GetSerializeSize(CTxOut{0, to_measure.ToScript()}));
    BOOST_CHECK_LE(static_cast<int64_t>(GetSerializeSize(output)) * 4, VALIDATION_INVITATION_OUTPUT_MAX_WEIGHT);
    // An invitation to validate that names no measurement, one to measure that names one, an unknown kind: not valid.
    CMeasurementInviteData bad{sent[0]};
    bad.measurement_id.SetNull();
    BOOST_CHECK(!bad.IsValid());
    bad = to_measure;
    bad.measurement_id = measured;
    BOOST_CHECK(!bad.IsValid());
    bad = sent[0];
    bad.measurement_type = 0x13;
    BOOST_CHECK(!bad.IsValid());
}

BOOST_AUTO_TEST_CASE(a_measurement_that_holds_its_two_seats_waits_no_more)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    FillTheDay(measurements);
    const uint256 before{measurements.GetStateHash()};
    const uint256 measured{AddMeasuredRate(measurements, 1, NOW - HOUR, /*measurer=*/2)};
    const auto sent{Invitations()};
    BOOST_REQUIRE_EQUAL(sent.size(), 2U);

    // One seat is stored: one more is wanted, for the one person who neither measured nor holds a seat.
    StoreSeat(measurements, sent[0]);
    for (int block = 1; block <= 20; ++block) {
        const auto more{Invitations(103, uint256{static_cast<uint8_t>(block)})};
        BOOST_REQUIRE_MESSAGE(more.size() == 1, "one seat held: " << more.size() << " invitations, not 1");
        BOOST_CHECK(more[0].measurement_id == measured);
        BOOST_CHECK_MESSAGE(more[0].invited_user.GetPubKey() == sent[1].invited_user.GetPubKey(), "the second seat went to the measurer or to the person who holds the first");
    }
    // Both are stored: the measurement waits no more, whatever happens to the invitations afterwards.
    BOOST_CHECK_EQUAL(Waiting(measurements), 1);
    StoreSeat(measurements, sent[1]);
    BOOST_CHECK(Invitations(103).empty());
    BOOST_CHECK_MESSAGE(Waiting(measurements) == 0, "a measurement that holds its two seats is still kept as waiting");
    BOOST_REQUIRE(measurements.MarkInviteUsed(sent[0].invite_id));
    BOOST_CHECK(Invitations(103).empty());
    BOOST_CHECK_EQUAL(Waiting(measurements), 0);
    // The record of the measurement is written again (as a validation does): it still holds its seats.
    BOOST_REQUIRE(measurements.WriteExchangeRate(measured, *measurements.ReadExchangeRate(measured)));
    BOOST_CHECK(Invitations(103).empty());
    BOOST_CHECK_MESSAGE(Waiting(measurements) == 0, "a measurement written again waits again, whatever the seats it holds");

    // The block that carried a seat is removed: the measurement waits again for that one seat.
    BOOST_REQUIRE(measurements.EraseInvite(sent[0].invite_id));
    const auto again{Invitations(103)};
    BOOST_REQUIRE_EQUAL(again.size(), 1U);
    BOOST_CHECK(again[0].invited_user.GetPubKey() == sent[0].invited_user.GetPubKey());
    // Everything is removed, in the order a chain is undone: nothing is left of the two indexes.
    BOOST_REQUIRE(measurements.EraseInvite(sent[1].invite_id));
    BOOST_CHECK_EQUAL(Invitations(103).size(), 2U);
    BOOST_REQUIRE(measurements.EraseExchangeRate(measured));
    BOOST_CHECK(Invitations(103).empty());
    BOOST_CHECK_MESSAGE(measurements.GetStateHash() == before, "the measurement and its seats are gone and the database is not what it was");

    // The other order (the measurement goes before its seats): the same.
    AddMeasuredRate(measurements, 1, NOW - HOUR, /*measurer=*/2);
    StoreSeat(measurements, sent[0]);
    StoreSeat(measurements, sent[1]);
    BOOST_REQUIRE(measurements.EraseExchangeRate(measured));
    BOOST_REQUIRE(measurements.EraseInvite(sent[0].invite_id));
    BOOST_REQUIRE(measurements.EraseInvite(sent[1].invite_id));
    BOOST_CHECK(measurements.GetStateHash() == before);
}

BOOST_AUTO_TEST_CASE(a_seat_held_is_not_drawn_again)
{
    // Twelve users: with one seat held, one invitation more, not two.
    for (int n = 1; n <= 12; ++n) AddUser(identity, n);
    FillTheDay(measurements);
    AddMeasuredWater(measurements, 1, NOW - HOUR, /*measurer=*/3, /*offline=*/true);
    const auto sent{Invitations()};
    BOOST_REQUIRE_EQUAL(sent.size(), 2U);
    StoreSeat(measurements, sent[1]);
    for (int block = 1; block <= 20; ++block) {
        const auto more{Invitations(103, uint256{static_cast<uint8_t>(block)})};
        BOOST_REQUIRE_MESSAGE(more.size() == 1, "one seat of two is held: " << more.size() << " invitations, not 1");
        BOOST_CHECK(more[0].invited_user.GetPubKey() != Key(3));
        BOOST_CHECK(more[0].invited_user.GetPubKey() != sent[1].invited_user.GetPubKey());
        BOOST_CHECK_EQUAL(more[0].measurement_type, 0x12);
    }
}

BOOST_AUTO_TEST_CASE(the_block_serves_the_measurements_that_waited_longest)
{
    for (int n = 1; n <= 60; ++n) AddUser(identity, n);
    std::map<uint256, int> number;
    // Stored newest first: the order of the dates decides, not the order of the writes.
    for (int n = 520; n >= 1; --n) number[AddMeasuredRate(measurements, n, NOW - 2 * HOUR + n, /*measurer=*/1 + n % 60)] = n;
    const auto sent{Invitations()};
    BOOST_REQUIRE_EQUAL(sent.size(), 1000U);
    std::map<uint256, int> seats;
    for (size_t i = 0; i < sent.size(); ++i) {
        ++seats[sent[i].measurement_id];
        // In the order they waited: invitations 0 and 1 for the oldest, and so on.
        BOOST_CHECK_MESSAGE(number[sent[i].measurement_id] == static_cast<int>(i / 2) + 1, "invitation " << i << " is for measurement " << number[sent[i].measurement_id]);
    }
    BOOST_CHECK_EQUAL(seats.size(), 500U);
    for (const auto& [id, count] : seats) BOOST_CHECK_MESSAGE(count == 2 && number[id] <= 500, "measurement " << number[id] << " holds " << count << " seats");
}

// What every node must draw from one known state. The number was read from
// the first run of this code, not computed apart: it says that a later change
// moved the validators, their order or the bytes of their invitations.
BOOST_AUTO_TEST_CASE(the_validators_of_a_known_state)
{
    for (int n = 1; n <= 30; ++n) AddUser(identity, n);
    FillTheDay(measurements);
    AddMeasuredWater(measurements, 1, NOW - 3 * HOUR, /*measurer=*/1, /*offline=*/true);
    AddMeasuredRate(measurements, 1, NOW - 2 * HOUR, /*measurer=*/2);
    AddMeasuredWater(measurements, 2, NOW - 1 * HOUR, /*measurer=*/3);
    BOOST_CHECK_EQUAL(Fingerprint(Invitations()).GetHex(), "ecd08c6b293a317e2af1d3fe975248eea693f7e3612c35dbe34a959f78b7f5da");
}

BOOST_AUTO_TEST_SUITE_END()
