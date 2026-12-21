// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// What a block owes for measurements (issue #16): a measurement made by an
// invited person and accepted by two invited validators is owed to its
// measurer and to the validators who said yes, base amount x launch
// multiplier. Nothing on the chain carries these payments yet.
//
// The expected amounts are written here as plain numbers of units (1 O = 100
// units), worked out apart from the code: 12 / 7 / 20 / 20 O, times 4 under
// 1,000 eligible users, times 3 from 1,000.

#include <consensus/brightid_integration.h>
#include <consensus/o_brightid_db.h>
#include <hash.h>
#include <key.h>
#include <measurement/measurement_system.h>
#include <measurement/o_block_payments.h>
#include <measurement/o_measurement_db.h>
#include <pubkey.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

using namespace OMeasurement;
using OMeasurementPay::Work;

namespace {
constexpr int64_t NOW{1'800'000'000};
constexpr int64_t YEAR{365 * 24 * 60 * 60};
constexpr int64_t HOUR{60 * 60};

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

void AddUser(OConsensus::CIdentityUserDB& db, int n, const std::string& context = "USA:OUSD")
{
    VerifiedUser user;
    user.brightid_address = "p:user" + std::to_string(n);
    user.context_id = context;
    user.status = BrightIDStatus::VERIFIED;
    user.is_active = true;
    user.verification_timestamp = NOW - YEAR;
    user.expiration_timestamp = NOW + YEAR;
    BOOST_REQUIRE(db.WriteUser(user.brightid_address, user));
    BOOST_REQUIRE(db.LinkAddresses(user.brightid_address, HexStr(Key(n))));
}

uint256 Id(const std::string& what, int n) { return (HashWriter{} << what << n).GetSHA256(); }

//! A water price as a block stores it for an invited person, with the answers of its validators.
WaterPriceMeasurement Water(int n, int64_t when, int measurer, const std::vector<int>& yes, const std::vector<int>& no = {},
                            bool offline = false, const std::string& currency = "USD")
{
    WaterPriceMeasurement m;
    m.measurement_id = Id("paid-water" + currency, n);
    m.submitter = Key(measurer);
    m.currency_code = currency;
    m.price = 1'500'000;
    m.price_per_liter = 1'500'000;
    m.timestamp = when;
    m.block_height = 101;
    m.invite_id = Id("answered-invitation-water" + currency, n);
    m.source = offline ? MeasurementSource::USER_OFFLINE : MeasurementSource::USER_ONLINE;
    for (const int v : yes) m.validators.push_back(Key(v));
    for (const int v : no) m.validators_against.push_back(Key(v));
    m.is_validated = ValidationAccepts(m.validators.size(), m.validators_against.size());
    return m;
}

ExchangeRateMeasurement Rate(int n, int64_t when, int measurer, const std::vector<int>& yes, const std::vector<int>& no = {})
{
    ExchangeRateMeasurement m;
    m.measurement_id = Id("paid-rate", n);
    m.submitter = Key(measurer);
    m.from_currency = "OUSD";
    m.to_currency = "USD";
    m.exchange_rate = 1.0;
    m.timestamp = when;
    m.block_height = 101;
    m.invite_id = Id("answered-invitation-rate", n);
    for (const int v : yes) m.validators.push_back(Key(v));
    for (const int v : no) m.validators_against.push_back(Key(v));
    m.is_validated = ValidationAccepts(m.validators.size(), m.validators_against.size());
    return m;
}

struct Databases : BasicTestingSetup {
    OConsensus::CIdentityUserDB identity{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
    CMeasurementDB measurements{1 << 20, /*memory_only=*/true, /*wipe_data=*/false};
    uint256 Store(const WaterPriceMeasurement& m)
    {
        BOOST_REQUIRE(measurements.WriteWaterPrice(m.measurement_id, m));
        return m.measurement_id;
    }
    uint256 Store(const ExchangeRateMeasurement& m)
    {
        BOOST_REQUIRE(measurements.WriteExchangeRate(m.measurement_id, m));
        return m.measurement_id;
    }
    std::vector<MeasurementPayment> Payments(int64_t time = NOW) { return BlockPayments(identity, measurements, time); }
    //! How many measurements the database keeps as owed.
    int Owed()
    {
        int n{0};
        measurements.ForEachPaymentDue([&](const CMeasurementDB::PaymentDue&) { ++n; return true; });
        return n;
    }
};

void CheckPayment(const MeasurementPayment& p, const uint256& measurement, const std::string& currency, int payee, Work work, CAmount amount)
{
    BOOST_CHECK(p.measurement_id == measurement);
    BOOST_CHECK_EQUAL(p.o_currency, currency);
    BOOST_CHECK(p.payee == Key(payee));
    BOOST_CHECK(p.work == work);
    BOOST_CHECK_EQUAL(p.amount, amount);
}
} // namespace

BOOST_FIXTURE_TEST_SUITE(o_block_payments_tests, Databases)

// Online water price, a currency of three users (times 4): the measurer 48 O,
// each of the two validators 28 O. The measurer first, then the validators in
// the order of their answers.
BOOST_AUTO_TEST_CASE(a_validated_measurement_pays_its_measurer_and_its_two_validators)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    const uint256 id{Store(Water(1, NOW - HOUR, /*measurer=*/1, /*yes=*/{3, 2}))};

    const auto payments{Payments()};
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    CheckPayment(payments[0], id, "OUSD", 1, Work::MEASUREMENT, 4800);
    CheckPayment(payments[1], id, "OUSD", 3, Work::VALIDATION, 2800);
    CheckPayment(payments[2], id, "OUSD", 2, Work::VALIDATION, 2800);
    BOOST_CHECK(!payments[0].offline);
    BOOST_CHECK_EQUAL(Owed(), 1);
}

// Offline: 20 O for the measurement and 20 O for a validation, times 4.
BOOST_AUTO_TEST_CASE(an_offline_measurement_pays_the_offline_amounts)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    const uint256 id{Store(Water(1, NOW - HOUR, 1, {2, 3}, {}, /*offline=*/true))};

    const auto payments{Payments()};
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    CheckPayment(payments[0], id, "OUSD", 1, Work::MEASUREMENT, 8000);
    CheckPayment(payments[1], id, "OUSD", 2, Work::VALIDATION, 8000);
    CheckPayment(payments[2], id, "OUSD", 3, Work::VALIDATION, 8000);
    BOOST_CHECK(payments[0].offline && payments[1].offline);
}

// An exchange rate is an online measurement, paid in the O currency measured.
BOOST_AUTO_TEST_CASE(an_exchange_rate_pays_the_online_amounts)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    const uint256 id{Store(Rate(1, NOW - HOUR, 2, {1, 3}))};

    const auto payments{Payments()};
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    CheckPayment(payments[0], id, "OUSD", 2, Work::MEASUREMENT, 4800);
    CheckPayment(payments[1], id, "OUSD", 1, Work::VALIDATION, 2800);
    CheckPayment(payments[2], id, "OUSD", 3, Work::VALIDATION, 2800);
    BOOST_CHECK(!payments[0].offline);
}

// Nothing is owed before two validators said yes, nor when two said no.
BOOST_AUTO_TEST_CASE(nothing_is_owed_until_two_validators_said_yes)
{
    for (int n = 1; n <= 4; ++n) AddUser(identity, n);
    Store(Water(1, NOW - 5 * HOUR, 1, {}));          // no answer yet
    Store(Water(2, NOW - 4 * HOUR, 1, {2}));         // one yes
    Store(Water(3, NOW - 3 * HOUR, 1, {2}, {3}));    // one yes, one no: a third is drawn
    Store(Water(4, NOW - 2 * HOUR, 1, {}, {2, 3}));  // refused
    Store(Water(5, NOW - 1 * HOUR, 1, {2}, {3, 4})); // refused by two of three
    Store(Rate(6, NOW - 1 * HOUR, 1, {2}));
    BOOST_CHECK_EQUAL(Owed(), 0);
    BOOST_CHECK(Payments().empty());
}

// Two of three said yes: the measurer and those two. The one who said no is not paid.
BOOST_AUTO_TEST_CASE(a_validator_who_said_no_to_an_accepted_measurement_is_not_paid)
{
    for (int n = 1; n <= 4; ++n) AddUser(identity, n);
    const uint256 id{Store(Water(1, NOW - HOUR, 1, /*yes=*/{2, 4}, /*no=*/{3}))};

    const auto payments{Payments()};
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    CheckPayment(payments[0], id, "OUSD", 1, Work::MEASUREMENT, 4800);
    CheckPayment(payments[1], id, "OUSD", 2, Work::VALIDATION, 2800);
    CheckPayment(payments[2], id, "OUSD", 4, Work::VALIDATION, 2800);
    for (const auto& p : payments) BOOST_CHECK(p.payee != Key(3));
}

// A record nobody was invited for (a command, a test, a bot) is never owed,
// whatever its flag says; nor one flagged validated without its two yes.
BOOST_AUTO_TEST_CASE(only_a_measurement_made_on_invitation_and_accepted_by_its_validators_is_owed)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    WaterPriceMeasurement not_invited{Water(1, NOW - HOUR, 1, {2, 3})};
    not_invited.invite_id.SetNull();
    Store(not_invited);
    WaterPriceMeasurement flag_only{Water(2, NOW - HOUR, 1, {2})};
    flag_only.is_validated = true;
    Store(flag_only);
    ExchangeRateMeasurement rate_not_invited{Rate(3, NOW - HOUR, 1, {2, 3})};
    rate_not_invited.invite_id.SetNull();
    Store(rate_not_invited);
    BOOST_CHECK_EQUAL(Owed(), 0);
    BOOST_CHECK(Payments().empty());
}

// A measurement marked paid is owed no more, and the mark is kept by the database.
BOOST_AUTO_TEST_CASE(a_measurement_paid_is_not_owed_again)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    WaterPriceMeasurement water{Water(1, NOW - 2 * HOUR, 1, {2, 3})};
    ExchangeRateMeasurement rate{Rate(2, NOW - HOUR, 1, {2, 3})};
    Store(water);
    Store(rate);
    BOOST_CHECK_EQUAL(Owed(), 2);
    BOOST_CHECK_EQUAL(Payments().size(), 6U);
    BOOST_CHECK(!measurements.ReadWaterPrice(water.measurement_id)->is_paid);

    water.is_paid = true;
    Store(water);
    BOOST_CHECK_EQUAL(Owed(), 1);
    auto payments{Payments()};
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    BOOST_CHECK(payments[0].measurement_id == rate.measurement_id);
    BOOST_CHECK(measurements.ReadWaterPrice(water.measurement_id)->is_paid);

    rate.is_paid = true;
    Store(rate);
    BOOST_CHECK_EQUAL(Owed(), 0);
    BOOST_CHECK(Payments().empty());
    BOOST_CHECK(measurements.ReadExchangeRate(rate.measurement_id)->is_paid);

    // Back to not paid (what the undo of a block writes): owed again.
    water.is_paid = false;
    Store(water);
    BOOST_CHECK_EQUAL(Owed(), 1);
}

// The key of the measurements owed follows the record: erased with it, moved
// with its date, set by the answer that makes the second yes.
BOOST_AUTO_TEST_CASE(the_list_of_what_is_owed_follows_the_records)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    WaterPriceMeasurement water{Water(1, NOW - 3 * HOUR, 1, {2})};
    Store(water);
    BOOST_CHECK_EQUAL(Owed(), 0);
    water.validators.push_back(Key(3)); // the second yes
    water.is_validated = true;
    Store(water);
    BOOST_CHECK_EQUAL(Owed(), 1);
    water.timestamp = NOW - 2 * HOUR; // the same record under another date: one key, not two
    Store(water);
    BOOST_CHECK_EQUAL(Owed(), 1);
    water.validators.pop_back(); // the answer undone
    water.is_validated = false;
    Store(water);
    BOOST_CHECK_EQUAL(Owed(), 0);
    water.validators.push_back(Key(3));
    Store(water);
    BOOST_CHECK_EQUAL(Owed(), 1);
    BOOST_REQUIRE(measurements.EraseWaterPrice(water.measurement_id));
    BOOST_CHECK_EQUAL(Owed(), 0);

    ExchangeRateMeasurement rate{Rate(2, NOW - 3 * HOUR, 1, {2, 3})};
    Store(rate);
    rate.timestamp = NOW - HOUR;
    Store(rate);
    BOOST_CHECK_EQUAL(Owed(), 1);
    rate.validators.pop_back();
    Store(rate);
    BOOST_CHECK_EQUAL(Owed(), 0);
    rate.validators.push_back(Key(3));
    Store(rate);
    BOOST_CHECK_EQUAL(Owed(), 1);
    BOOST_REQUIRE(measurements.EraseExchangeRate(rate.measurement_id));
    BOOST_CHECK_EQUAL(Owed(), 0);
    BOOST_CHECK(Payments().empty());
}

// An erased record leaves nothing behind: the database is what it was before
// the record (its fingerprint covers every key, the keys of what is owed too).
BOOST_AUTO_TEST_CASE(an_erased_measurement_leaves_no_key_of_what_is_owed)
{
    const uint256 empty{measurements.GetStateHash()};
    const WaterPriceMeasurement water{Water(1, NOW - HOUR, 1, {2, 3})};
    Store(water);
    BOOST_CHECK(measurements.GetStateHash() != empty);
    BOOST_REQUIRE(measurements.EraseWaterPrice(water.measurement_id));
    BOOST_CHECK(measurements.GetStateHash() == empty);

    const ExchangeRateMeasurement rate{Rate(2, NOW - HOUR, 1, {2, 3})};
    Store(rate);
    BOOST_CHECK(measurements.GetStateHash() != empty);
    BOOST_REQUIRE(measurements.EraseExchangeRate(rate.measurement_id));
    BOOST_CHECK(measurements.GetStateHash() == empty);
}

// The multiplier is that of the currency of the measurement: 1,000 eligible
// users in OUSD (times 3: 36 O and 21 O), three in OEUR (times 4: 48 O and 28 O).
BOOST_AUTO_TEST_CASE(the_multiplier_follows_the_number_of_users_of_the_currency)
{
    for (int n = 1; n <= 999; ++n) AddUser(identity, n);
    for (int n = 2001; n <= 2003; ++n) AddUser(identity, n, "FRA:OEUR");
    const uint256 usd{Store(Water(1, NOW - 2 * HOUR, 1, {2, 3}))};
    const uint256 eur{Store(Water(2, NOW - HOUR, 2001, {2002, 2003}, {}, false, "EUR"))};

    auto payments{Payments()};
    BOOST_REQUIRE_EQUAL(payments.size(), 6U);
    CheckPayment(payments[0], usd, "OUSD", 1, Work::MEASUREMENT, 4800); // 999 users: still times 4
    CheckPayment(payments[1], usd, "OUSD", 2, Work::VALIDATION, 2800);
    CheckPayment(payments[3], eur, "OEUR", 2001, Work::MEASUREMENT, 4800);

    AddUser(identity, 1000); // the thousandth user of OUSD
    payments = Payments();
    BOOST_REQUIRE_EQUAL(payments.size(), 6U);
    CheckPayment(payments[0], usd, "OUSD", 1, Work::MEASUREMENT, 3600);
    CheckPayment(payments[1], usd, "OUSD", 2, Work::VALIDATION, 2100);
    CheckPayment(payments[2], usd, "OUSD", 3, Work::VALIDATION, 2100);
    CheckPayment(payments[3], eur, "OEUR", 2001, Work::MEASUREMENT, 4800);
    CheckPayment(payments[4], eur, "OEUR", 2002, Work::VALIDATION, 2800);
    CheckPayment(payments[5], eur, "OEUR", 2003, Work::VALIDATION, 2800);
}

// A currency nobody eligible is left in is still paid for the work done, at
// the multiplier of the smallest number of users.
BOOST_AUTO_TEST_CASE(a_currency_without_eligible_users_is_still_paid)
{
    const uint256 id{Store(Water(1, NOW - HOUR, 1, {2, 3}, {}, false, "CHF"))};
    const auto payments{Payments()};
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    CheckPayment(payments[0], id, "OCHF", 1, Work::MEASUREMENT, 4800);
}

// The measurement measured first is paid first; a block pays at most 500
// measurements and never a part of one.
BOOST_AUTO_TEST_CASE(a_block_pays_the_oldest_first_and_at_most_five_hundred_measurements)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    // Stored newest first: the order is the date of the measurement, not the order of writing.
    for (int n = 502; n >= 1; --n) Store(Water(n, NOW - 1000 + n, 1, {2, 3}));
    BOOST_CHECK_EQUAL(Owed(), 502);

    const auto payments{Payments()};
    BOOST_REQUIRE_EQUAL(payments.size(), 1500U);
    BOOST_CHECK(payments[0].measurement_id == Id("paid-waterUSD", 1));
    BOOST_CHECK(payments[3].measurement_id == Id("paid-waterUSD", 2));
    BOOST_CHECK(payments[1499].measurement_id == Id("paid-waterUSD", 500));
    BOOST_CHECK(payments[1499].work == Work::VALIDATION);

    // Water prices and exchange rates share the order of their dates.
    const uint256 oldest{Store(Rate(1, NOW - 2000, 3, {1, 2}))};
    BOOST_CHECK(Payments()[0].measurement_id == oldest);
    BOOST_CHECK_EQUAL(Payments().size(), 1500U);
}

// The same state gives the same list; without the time of a block before, nothing.
BOOST_AUTO_TEST_CASE(the_same_state_gives_the_same_payments)
{
    for (int n = 1; n <= 3; ++n) AddUser(identity, n);
    Store(Water(1, NOW - 2 * HOUR, 1, {2, 3}));
    Store(Rate(2, NOW - HOUR, 2, {3, 1}));
    const auto first{Payments()};
    BOOST_CHECK_EQUAL(first.size(), 6U);
    BOOST_CHECK(first == Payments());
    BOOST_CHECK(Payments(0).empty());
    BOOST_CHECK(Payments(-1).empty());
}

// The payments of one measurement, from its record alone.
BOOST_AUTO_TEST_CASE(the_payments_of_one_measurement)
{
    CMeasurementDB::PaymentDue due;
    due.measurement_id = uint256{7};
    due.measurer = Key(1);
    due.o_currency = "OJPY";
    due.offline = true;
    due.validators = {Key(2), Key(3)};
    due.validators_against = {Key(4)};
    const auto payments{PaymentsOf(due, /*eligible_users=*/100'000)}; // times 1
    BOOST_REQUIRE_EQUAL(payments.size(), 3U);
    CheckPayment(payments[0], uint256{7}, "OJPY", 1, Work::MEASUREMENT, 2000);
    CheckPayment(payments[1], uint256{7}, "OJPY", 2, Work::VALIDATION, 2000);
    CheckPayment(payments[2], uint256{7}, "OJPY", 3, Work::VALIDATION, 2000);
    due.offline = false;
    const auto online{PaymentsOf(due, 10'000)}; // times 2
    BOOST_REQUIRE_EQUAL(online.size(), 3U);
    CheckPayment(online[0], uint256{7}, "OJPY", 1, Work::MEASUREMENT, 2400);
    CheckPayment(online[1], uint256{7}, "OJPY", 2, Work::VALIDATION, 1400);

    // A record with a third yes (the node never writes one: a third validator
    // is drawn only after a yes and a no): the first two are paid, so that a
    // block never carries more than three payments for a measurement.
    due.validators = {Key(2), Key(3), Key(5)};
    const auto capped{PaymentsOf(due, 10'000)};
    BOOST_REQUIRE_EQUAL(capped.size(), 3U);
    CheckPayment(capped[2], uint256{7}, "OJPY", 3, Work::VALIDATION, 1400);
}

BOOST_AUTO_TEST_SUITE_END()
