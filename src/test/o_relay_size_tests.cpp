// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opencodes.org/licenses/mit-license.php.

// The default relay limit for data-carrying outputs (MAX_OP_RETURN_RELAY,
// option -datacarriersize) against the size of each O message, built through
// its own ToScript(). The limit is a relay and mining policy, not a consensus
// rule. No key is used: a signature here is a byte string of the largest DER
// ECDSA length (72), a public key is 33 bytes.

#include <policy/policy.h>
#include <primitives/o_transactions.h>
#include <protocol.h>
#include <pubkey.h>
#include <script/script.h>
#include <script/solver.h>
#include <uint256.h>

#include <boost/test/unit_test.hpp>

#include <optional>
#include <string>
#include <vector>

using namespace OTransactions;

namespace {
using Bytes = std::vector<unsigned char>;
constexpr size_t SIG{72};            //!< largest DER ECDSA signature
constexpr size_t URL_PROOF_MAX{500}; //!< largest URL proof ValidateWaterPriceProof accepts (consensus/o_tx_validation.cpp)
constexpr int64_t T{1797000000};
//! ML-DSA-44 signature length (FIPS 204): what a hybrid provider approval adds to provider_sig.
constexpr size_t MLDSA44_SIG{2420};

CPubKey Pk()
{
    Bytes b(33, 0x11);
    b[0] = 0x02;
    return CPubKey{b};
}

bool RelayedByDefault(const CScript& s)
{
    TxoutType type;
    return IsStandard(s, std::optional<unsigned>{MAX_OP_RETURN_RELAY}, type) && type == TxoutType::NULL_DATA;
}

CUserVerificationData UserVerify(size_t provider_sig)
{
    CUserVerificationData u;
    u.user_id = std::string(43, 'a');
    u.identity_provider = "brightid";
    u.country_code = "USA";
    u.birth_currency = "OUSD";
    u.verification_data = "{\"unique\":true,\"contextIds\":[\"" + std::string(43, 'a') + "\"],\"timestamp\":1797000000000,\"app\":\"o-blockchain\"}";
    u.provider_sig = Bytes(provider_sig, 1);
    u.timestamp = T;
    u.o_pubkey = Pk();
    u.user_sig = Bytes(SIG, 1);
    return u;
}

CWaterPriceMeasurementData WaterPrice(size_t url_length)
{
    CWaterPriceMeasurementData w;
    w.currency_code = "USD";
    w.price = 1500000;
    w.measurer = Pk();
    w.timestamp = T;
    w.invite_id = uint256::ONE;
    w.proof_type = "url";
    w.proof_data = "https://" + std::string(url_length - 8, 'x');
    w.signature = Bytes(SIG, 1);
    return w;
}
} // namespace

BOOST_AUTO_TEST_SUITE(o_relay_size_tests)

BOOST_AUTO_TEST_CASE(upstream_default_was_below_every_signed_o_message)
{
    // Why the default had to change: a key and a signature alone are above 83.
    BOOST_CHECK_GT(33 + 70, 83);
    CMeasurementValidationData m;
    m.measurement_id = uint256::ONE;
    m.validator = Pk();
    m.timestamp = T;
    m.signature = Bytes(70, 1);
    BOOST_CHECK(m.IsValid());
    BOOST_CHECK_GT(m.ToScript().size(), 83U);
}

BOOST_AUTO_TEST_CASE(each_o_message_type_is_relayed_by_default)
{
    const auto u{UserVerify(SIG)};
    BOOST_CHECK(u.IsValid());
    BOOST_TEST_MESSAGE("USER_VERIFY " << u.ToScript().size());
    BOOST_CHECK(RelayedByDefault(u.ToScript()));

    const auto w{WaterPrice(80)};
    BOOST_CHECK(w.IsValid());
    BOOST_TEST_MESSAGE("WATER_PRICE " << w.ToScript().size());
    BOOST_CHECK(RelayedByDefault(w.ToScript()));

    CExchangeRateMeasurementData e;
    e.from_currency = "OUSD";
    e.to_currency = "USD";
    e.exchange_rate = 1000000;
    e.measurer = Pk();
    e.timestamp = T;
    e.invite_id = uint256::ONE;
    e.proof_data = "https://" + std::string(72, 'x');
    e.signature = Bytes(SIG, 1);
    BOOST_CHECK(e.IsValid());
    BOOST_TEST_MESSAGE("EXCHANGE_RATE " << e.ToScript().size());
    BOOST_CHECK(RelayedByDefault(e.ToScript()));

    CMeasurementValidationData m;
    m.measurement_id = uint256::ONE;
    m.validator = Pk();
    m.timestamp = T;
    m.validation_notes = "price does not match the page at the link";
    m.signature = Bytes(SIG, 1);
    BOOST_CHECK(m.IsValid());
    BOOST_TEST_MESSAGE("MEASUREMENT_VALIDATION " << m.ToScript().size());
    BOOST_CHECK(RelayedByDefault(m.ToScript()));

    CMeasurementInviteData i;
    i.invite_id = uint256::ONE;
    i.invited_user = Pk();
    i.currency_code = "OUSD";
    i.created_at = T;
    i.expires_at = T + 86400;
    BOOST_CHECK(i.IsValid());
    BOOST_TEST_MESSAGE("MEASUREMENT_INVITE " << i.ToScript().size());
    BOOST_CHECK(RelayedByDefault(i.ToScript()));
    i.signature = Bytes(SIG, 1); // not signed today; it still fits if it becomes signed
    BOOST_CHECK(RelayedByDefault(i.ToScript()));
}

BOOST_AUTO_TEST_CASE(longest_url_proof_the_node_accepts_is_relayed_by_default)
{
    // The largest message for which the code states a cap: 689 bytes of the
    // 700 a node relays by default. (This check kept 16 bytes free for two
    // format changes then under review, the one-byte pushes and the algorithm
    // byte; both are in. The container of the measurement, a quantity and a
    // unit, then took 9 bytes: 11 are left. The exact size is checked, so the
    // next change of format shows here.)
    const auto w{WaterPrice(URL_PROOF_MAX)};
    BOOST_CHECK(w.IsValid());
    BOOST_TEST_MESSAGE("WATER_PRICE, URL proof of 500: " << w.ToScript().size());
    BOOST_CHECK_EQUAL(w.ToScript().size(), 689U);
    BOOST_CHECK_LE(w.ToScript().size() + 11, MAX_OP_RETURN_RELAY);
    BOOST_CHECK(RelayedByDefault(w.ToScript()));
}

BOOST_AUTO_TEST_CASE(one_byte_above_the_default_is_refused_as_before)
{
    // Grow the proof until the script has exactly the default size, then one more byte.
    // (This direct call skips the cap of ValidateWaterPriceProof of 500; only the relay rule is under test.)
    size_t n{URL_PROOF_MAX};
    while (WaterPrice(n).ToScript().size() < MAX_OP_RETURN_RELAY) ++n;
    BOOST_CHECK_EQUAL(WaterPrice(n).ToScript().size(), MAX_OP_RETURN_RELAY);
    BOOST_CHECK(RelayedByDefault(WaterPrice(n).ToScript()));
    BOOST_CHECK_EQUAL(WaterPrice(n + 1).ToScript().size(), MAX_OP_RETURN_RELAY + 1);
    BOOST_CHECK(!RelayedByDefault(WaterPrice(n + 1).ToScript()));

    // The operator's override still decides: a higher -datacarriersize accepts it, none refuses all.
    TxoutType type;
    BOOST_CHECK(IsStandard(WaterPrice(n + 1).ToScript(), std::optional<unsigned>{MAX_OP_RETURN_RELAY + 1}, type));
    BOOST_CHECK(!IsStandard(WaterPrice(80).ToScript(), std::nullopt, type));
    BOOST_CHECK(!IsStandard(WaterPrice(80).ToScript(), std::optional<unsigned>{83}, type));
}

BOOST_AUTO_TEST_CASE(a_hybrid_provider_approval_does_not_fit_this_default)
{
    // Named limit, not a goal: an approval that also carries an ML-DSA-44
    // signature is several thousand bytes. If hybrid approvals are adopted,
    // the default has to be raised again (or the approval carried another way).
    const auto u{UserVerify(SIG + MLDSA44_SIG)};
    BOOST_TEST_MESSAGE("USER_VERIFY with a hybrid approval: " << u.ToScript().size());
    BOOST_CHECK_GT(u.ToScript().size(), MAX_OP_RETURN_RELAY);
    BOOST_CHECK(!RelayedByDefault(u.ToScript()));
}

// The name of a message between nodes travels in 12 bytes of the header. A
// longer name can never arrive, and a node that tried to send one would stop
// on an assertion. "getmeasureinv" was 13: the request it named, and the code
// that answered it, could not run.
BOOST_AUTO_TEST_CASE(every_message_name_fits_the_header)
{
    BOOST_CHECK_EQUAL(CMessageHeader::MESSAGE_TYPE_SIZE, 12U);
    for (const std::string& name : ALL_NET_MESSAGE_TYPES) {
        BOOST_CHECK_MESSAGE(name.size() <= CMessageHeader::MESSAGE_TYPE_SIZE,
                            "the message name \"" << name << "\" has " << name.size() << " characters: it cannot be sent or received");
        BOOST_CHECK(!name.empty());
    }
}

BOOST_AUTO_TEST_SUITE_END()
