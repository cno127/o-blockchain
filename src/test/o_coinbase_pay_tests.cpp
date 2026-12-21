// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// How a reward transaction carries the payments of measurers and validators
// (issue #16): one run of outputs, a marker per currency then its payments.
// Pure functions; nothing on the chain calls them yet.

#include <addresstype.h>
#include <consensus/amount.h>
#include <consensus/o_coinbase_mint.h>
#include <consensus/o_coinbase_pay.h>
#include <key.h>
#include <measurement/o_block_payments.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <uint256.h>

#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

using namespace OConsensus;
using OMeasurement::MeasurementPayment;
using OMeasurementPay::Work;

namespace {
CPubKey Key(int n)
{
    std::vector<unsigned char> secret(32, 0);
    secret[0] = 0x01;
    secret[31] = static_cast<unsigned char>(n);
    CKey key;
    key.Set(secret.begin(), secret.end(), /*fCompressedIn=*/true);
    return key.GetPubKey();
}
CScript To(int n) { return GetScriptForDestination(PKHash(Key(n))); }
CTxOut Pay(CAmount amount, int n) { return CTxOut{amount, To(n)}; }
CTxOut Marker(const std::string& currency, uint32_t count, CAmount value = 0) { return CTxOut{value, PayMarkerScript(currency, count)}; }
const CTxOut MINER{5000, CScript() << OP_TRUE};
} // namespace

BOOST_FIXTURE_TEST_SUITE(o_coinbase_pay_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(a_marker_is_read_back_as_written)
{
    std::string currency;
    uint32_t count{0};
    BOOST_CHECK(ReadPayMarker(PayMarkerScript("OUSD", 3), currency, count) == PayMarkerKind::MARKER);
    BOOST_CHECK_EQUAL(currency, "OUSD");
    BOOST_CHECK_EQUAL(count, 3U);
    BOOST_CHECK(ReadPayMarker(PayMarkerScript("OEUR", 70000), currency, count) == PayMarkerKind::MARKER);
    BOOST_CHECK_EQUAL(count, 70000U);

    // An ordinary output, and the marker of the mint, are not markers of payments.
    BOOST_CHECK(ReadPayMarker(To(1), currency, count) == PayMarkerKind::NOT_A_MARKER);
    BOOST_CHECK(ReadPayMarker(MintMarkerScript("OUSD", 3), currency, count) == PayMarkerKind::NOT_A_MARKER);
    BOOST_CHECK(ReadPayMarker(CScript() << OP_RETURN, currency, count) == PayMarkerKind::NOT_A_MARKER);
    // And a marker of payments is not one of the mint.
    BOOST_CHECK(ReadMintMarker(PayMarkerScript("OUSD", 3), currency, count) == MintMarkerKind::NOT_A_MARKER);

    // Starts like a marker and is not one.
    const std::vector<unsigned char> tag{'O', 'P', 'A', 'Y'};
    const std::vector<unsigned char> four{1, 0, 0, 0};
    BOOST_CHECK(ReadPayMarker(CScript() << OP_RETURN << tag, currency, count) == PayMarkerKind::MALFORMED);
    BOOST_CHECK(ReadPayMarker(CScript() << OP_RETURN << tag << std::vector<unsigned char>{'o', 'u', 's', 'd'} << four, currency, count) == PayMarkerKind::MALFORMED);
    BOOST_CHECK(ReadPayMarker(CScript() << OP_RETURN << tag << std::vector<unsigned char>{'O', 'U', 'S', 'D'} << std::vector<unsigned char>{1, 0}, currency, count) == PayMarkerKind::MALFORMED);
    BOOST_CHECK(ReadPayMarker(CScript() << OP_RETURN << tag << std::vector<unsigned char>(9, 'A') << four, currency, count) == PayMarkerKind::MALFORMED);
    BOOST_CHECK(ReadPayMarker(PayMarkerScript("OUSD", 3) << OP_TRUE, currency, count) == PayMarkerKind::MALFORMED);
}

BOOST_AUTO_TEST_CASE(the_run_is_read_from_the_outputs_alone)
{
    // The miner, a mint, then the payments of two currencies.
    const std::vector<CTxOut> vout{
        MINER,
        CTxOut{0, MintMarkerScript("OUSD", 1)}, Pay(900, 9),
        Marker("OEUR", 1), Pay(4800, 4),
        Marker("OUSD", 3), Pay(4800, 1), Pay(2800, 2), Pay(2800, 3),
    };
    const CoinbasePay pay{ReadCoinbasePay(vout)};
    BOOST_REQUIRE(pay.well_formed);
    BOOST_CHECK_EQUAL(pay.total, 4800 + 4800 + 2800 + 2800);
    BOOST_REQUIRE_EQUAL(pay.groups.size(), 2U);
    BOOST_CHECK_EQUAL(pay.groups[0].first, "OEUR");
    BOOST_CHECK_EQUAL(pay.groups[0].second, 1U);
    BOOST_CHECK_EQUAL(pay.groups[1].first, "OUSD");
    BOOST_CHECK_EQUAL(pay.groups[1].second, 3U);
    BOOST_CHECK(pay.outputs == std::vector<CTxOut>(vout.begin() + 3, vout.end()));
    BOOST_CHECK(pay.is_pay == (std::vector<bool>{false, false, false, true, true, true, true, true, true}));

    // The mint is read as before; today its reader counts the payments as the
    // miner's (the change that carries them takes them out of the miner's limit).
    const CoinbaseMint mint{ReadCoinbaseMint(vout)};
    BOOST_CHECK(mint.well_formed);
    BOOST_CHECK_EQUAL(mint.total, 900);
    BOOST_CHECK_EQUAL(mint.miner_value, 5000 + pay.total);

    // No payment: nothing, and well formed.
    const CoinbasePay none{ReadCoinbasePay({MINER, CTxOut{0, MintMarkerScript("OUSD", 1)}, Pay(900, 9)})};
    BOOST_CHECK(none.well_formed && none.outputs.empty() && none.groups.empty());
    BOOST_CHECK_EQUAL(none.total, 0);
}

BOOST_AUTO_TEST_CASE(a_run_that_is_not_well_formed_is_refused)
{
    const auto well_formed{[](const std::vector<CTxOut>& vout) { return ReadCoinbasePay(vout).well_formed; }};
    BOOST_CHECK(well_formed({MINER, Marker("OUSD", 2), Pay(10, 1), Pay(10, 2)}));
    // A marker that holds coins.
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 2, 1), Pay(10, 1), Pay(10, 2)}));
    // A marker for no payment, or for more than are there.
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 0), Pay(10, 1)}));
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 3), Pay(10, 1), Pay(10, 2)}));
    // A payment of nothing, or of more than exists.
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 2), Pay(10, 1), Pay(0, 2)}));
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 1), Pay(MAX_MONEY + 1, 1)}));
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 2), Pay(MAX_MONEY, 1), Pay(1, 2)}));
    BOOST_CHECK(well_formed({MINER, Marker("OUSD", 2), Pay(MAX_MONEY - 1, 1), Pay(1, 2)}));
    // A marker where a payment is announced.
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 2), Pay(10, 1), Marker("OEUR", 1), Pay(10, 2)}));
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 2), Pay(10, 1), Marker("OEUR", 1, /*value=*/10)})); // holding coins, it is still a marker
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 2), Pay(10, 1), CTxOut{10, MintMarkerScript("OEUR", 1)}, Pay(10, 2)}));
    // The same currency twice, or the currencies out of order.
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 1), Pay(10, 1), Marker("OUSD", 1), Pay(10, 2)}));
    BOOST_CHECK(!well_formed({MINER, Marker("OUSD", 1), Pay(10, 1), Marker("OEUR", 1), Pay(10, 2)}));
    BOOST_CHECK(well_formed({MINER, Marker("OEUR", 1), Pay(10, 2), Marker("OUSD", 1), Pay(10, 1)}));
    // Two runs.
    BOOST_CHECK(!well_formed({Marker("OEUR", 1), Pay(10, 2), MINER, Marker("OUSD", 1), Pay(10, 1)}));
    // Something that starts like a marker.
    BOOST_CHECK(!well_formed({MINER, CTxOut{0, PayMarkerScript("OUSD", 1) << OP_TRUE}, Pay(10, 1)}));

    // At most 1,500 payments, all currencies together.
    std::vector<CTxOut> full{MINER, Marker("OEUR", 1), Pay(10, 2), Marker("OUSD", 1499)};
    for (int n = 0; n < 1499; ++n) full.push_back(Pay(10, 1));
    BOOST_CHECK(well_formed(full));
    full[3] = Marker("OUSD", 1500);
    full.push_back(Pay(10, 1));
    BOOST_CHECK(!well_formed(full));
    std::vector<CTxOut> one_group{MINER, Marker("OUSD", 1501)};
    for (int n = 0; n < 1501; ++n) one_group.push_back(Pay(10, 1));
    BOOST_CHECK(!well_formed(one_group));
}

BOOST_AUTO_TEST_CASE(the_outputs_of_a_list_of_payments)
{
    const uint256 a{uint256{1}}, b{uint256{2}};
    // As BlockPayments gives them: by measurement, the measurer then the validators.
    const std::vector<MeasurementPayment> payments{
        {a, "OUSD", Key(1), Work::MEASUREMENT, false, 4800},
        {a, "OUSD", Key(2), Work::VALIDATION, false, 2800},
        {a, "OUSD", Key(3), Work::VALIDATION, false, 2800},
        {b, "OEUR", Key(4), Work::MEASUREMENT, true, 8000},
        {b, "OEUR", Key(5), Work::VALIDATION, true, 8000},
        {b, "OEUR", Key(6), Work::VALIDATION, true, 8000},
    };
    const std::vector<CTxOut> outputs{OMeasurement::PaymentOutputs(payments)};
    const std::vector<CTxOut> expected{
        Marker("OEUR", 3), Pay(8000, 4), Pay(8000, 5), Pay(8000, 6),
        Marker("OUSD", 3), Pay(4800, 1), Pay(2800, 2), Pay(2800, 3),
    };
    BOOST_CHECK(outputs == expected);

    // What is built is read back whole, behind a miner's output.
    std::vector<CTxOut> vout{MINER};
    vout.insert(vout.end(), outputs.begin(), outputs.end());
    const CoinbasePay pay{ReadCoinbasePay(vout)};
    BOOST_REQUIRE(pay.well_formed);
    BOOST_CHECK(pay.outputs == outputs);
    BOOST_CHECK_EQUAL(pay.total, 4800 + 2800 + 2800 + 3 * 8000);

    BOOST_CHECK(OMeasurement::PaymentOutputs({}).empty());
}

BOOST_AUTO_TEST_SUITE_END()
