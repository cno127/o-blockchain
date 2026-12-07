// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// The "which algorithm" byte of the public keys carried by O messages (primitives/o_key.h).

#include <consensus/identity_provider_registry.h>
#include <key.h>
#include <primitives/o_key.h>
#include <primitives/o_transactions.h>
#include <pubkey.h>
#include <streams.h>
#include <test/util/setup_common.h>
#include <uint256.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <exception>
#include <string>
#include <vector>

using namespace OTransactions;

namespace {

CKey MakeKey(unsigned char fill, bool compressed = true)
{
    std::vector<unsigned char> secret(32, fill);
    CKey key;
    key.Set(secret.begin(), secret.end(), compressed);
    return key;
}

template <typename T>
std::vector<unsigned char> Ser(const T& obj)
{
    DataStream ds{};
    ds << obj;
    std::vector<unsigned char> out;
    for (const std::byte b : ds) out.push_back(static_cast<unsigned char>(b));
    return out;
}

template <typename T>
bool RoundTrip(const T& obj, T& back)
{
    DataStream ds{};
    ds << obj;
    try {
        ds >> back;
    } catch (const std::exception&) {
        return false;
    }
    return ds.empty();
}

/** The same key bytes under another algorithm label. */
OKey Relabel(const OKey& key, uint8_t alg) { return OKey(alg, key.GetBytes()); }

CUserVerificationData MakeUserVerification(const CPubKey& pubkey)
{
    CUserVerificationData d;
    d.user_id = "user-1";
    d.identity_provider = "kyc_usa";
    d.country_code = "USA";
    d.birth_currency = "OUSD";
    d.verification_data = "{\"proof\":1}";
    d.provider_sig = {0x01};
    d.timestamp = 1700000000;
    d.expiration = 0;
    d.o_pubkey = pubkey;
    d.user_sig = {0x01};
    return d;
}

CWaterPriceMeasurementData MakeWaterPrice(const CPubKey& pubkey)
{
    CWaterPriceMeasurementData d;
    d.currency_code = "USD";
    d.price = 1500000;
    d.measurer = pubkey;
    d.timestamp = 1700000000;
    d.invite_id = uint256::ONE;
    d.proof_type = "url";
    d.proof_data = "https://example.org/water";
    d.signature = {0x01};
    return d;
}

CExchangeRateMeasurementData MakeExchangeRate(const CPubKey& pubkey)
{
    CExchangeRateMeasurementData d;
    d.from_currency = "OUSD";
    d.to_currency = "USD";
    d.exchange_rate = 1000000;
    d.measurer = pubkey;
    d.timestamp = 1700000000;
    d.invite_id = uint256::ONE;
    d.proof_data = "https://example.org/rate";
    d.signature = {0x01};
    return d;
}

CMeasurementValidationData MakeValidation(const CPubKey& pubkey)
{
    CMeasurementValidationData d;
    d.measurement_id = uint256::ONE;
    d.measurement_type = OTxType::WATER_PRICE;
    d.validator = pubkey;
    d.validation_result = true;
    d.timestamp = 1700000000;
    d.validation_notes = "ok";
    d.signature = {0x01};
    return d;
}

CMeasurementInviteData MakeInvite(const CPubKey& pubkey)
{
    CMeasurementInviteData d;
    d.invite_id = uint256::ONE;
    d.invited_user = pubkey;
    d.measurement_type = 0x02;
    d.currency_code = "USD";
    d.created_at = 1700000000;
    d.expires_at = 1700086400;
    d.block_height = 10;
    d.signature = {0x01};
    return d;
}

/**
 * For one message type: the key field costs exactly one byte more than a bare
 * CPubKey, the message round-trips with its label, and the label is covered by
 * the message hash. `key` is the accessor of the message's key field.
 */
template <typename T, typename KeyAccessor>
void CheckMessage(T msg, const CPubKey& pubkey, KeyAccessor key)
{
    // On the wire: 0x01, then what a CPubKey wrote before (length 33 + 33 bytes).
    const std::vector<unsigned char> key_ser = Ser(key(msg));
    const std::vector<unsigned char> old_ser = Ser(pubkey);
    BOOST_CHECK_EQUAL(key_ser.size(), old_ser.size() + 1);
    BOOST_CHECK_EQUAL(key_ser[0], O_KEY_ALG_SECP256K1);
    BOOST_CHECK(std::vector<unsigned char>(key_ser.begin() + 1, key_ser.end()) == old_ser);

    // Round trip keeps the label and the key.
    T back;
    BOOST_REQUIRE(RoundTrip(msg, back));
    BOOST_CHECK(key(back) == key(msg));
    BOOST_CHECK_EQUAL(key(back).GetAlgorithm(), O_KEY_ALG_SECP256K1);
    BOOST_CHECK(key(back).GetPubKey() == pubkey);
    BOOST_CHECK(back.GetHash() == msg.GetHash());
    BOOST_CHECK(Ser(back) == Ser(msg));

    // Same key bytes under an undefined label: parses, keeps its label, but the message is
    // invalid and its hash is another one (the label is inside what is signed).
    const uint256 hash = msg.GetHash();
    const size_t size = Ser(msg).size();
    for (const uint8_t alg : {uint8_t{0x00}, uint8_t{0x02}, uint8_t{0xff}}) {
        T relabelled = msg;
        key(relabelled) = Relabel(key(msg), alg);
        BOOST_CHECK(!relabelled.IsValid());
        BOOST_CHECK(relabelled.GetHash() != hash);
        BOOST_CHECK_EQUAL(Ser(relabelled).size(), size);
        T back2;
        BOOST_REQUIRE(RoundTrip(relabelled, back2));
        BOOST_CHECK_EQUAL(key(back2).GetAlgorithm(), alg);
        BOOST_CHECK(key(back2).GetBytes() == key(msg).GetBytes());
        BOOST_CHECK(!key(back2).GetPubKey().IsValid());
    }
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_key_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(okey_secp256k1_form)
{
    const CKey key = MakeKey(0x11);
    const CPubKey pubkey = key.GetPubKey();
    BOOST_REQUIRE(pubkey.IsCompressed());

    const OKey okey(pubkey);
    BOOST_CHECK_EQUAL(okey.GetAlgorithm(), O_KEY_ALG_SECP256K1);
    BOOST_CHECK(okey.IsKnownAlgorithm());
    BOOST_CHECK(okey.IsValid());
    BOOST_CHECK(!okey.IsNull());
    BOOST_CHECK(okey.GetPubKey() == pubkey);

    // algorithm | length | 33 key bytes
    const std::vector<unsigned char> ser = Ser(okey);
    BOOST_REQUIRE(ser.size() == 35);
    BOOST_CHECK_EQUAL(ser[0], O_KEY_ALG_SECP256K1);
    BOOST_CHECK_EQUAL(ser[1], 33U);
    BOOST_CHECK(std::vector<unsigned char>(ser.begin() + 2, ser.end()) == std::vector<unsigned char>(pubkey.begin(), pubkey.end()));

    OKey back;
    BOOST_REQUIRE(RoundTrip(okey, back));
    BOOST_CHECK(back == okey);
}

BOOST_AUTO_TEST_CASE(okey_unset_is_never_valid)
{
    const OKey unset;
    BOOST_CHECK(unset.IsNull());
    BOOST_CHECK(!unset.IsValid());
    BOOST_CHECK(!unset.IsKnownAlgorithm());
    BOOST_CHECK(!unset.GetPubKey().IsValid());
    BOOST_CHECK(Ser(unset) == (std::vector<unsigned char>{0x00, 0x00}));

    // An empty CPubKey gives the unset key, not a secp256k1 key of length 0.
    BOOST_CHECK(OKey(CPubKey()) == unset);

    // Label 0x00 on real key bytes is refused too.
    const CPubKey pubkey = MakeKey(0x11).GetPubKey();
    const OKey zero(O_KEY_ALG_NONE, std::vector<unsigned char>(pubkey.begin(), pubkey.end()));
    BOOST_CHECK(!zero.IsNull());
    BOOST_CHECK(!zero.IsValid());
    BOOST_CHECK(!zero.GetPubKey().IsValid());
}

BOOST_AUTO_TEST_CASE(okey_secp256k1_malformed_refused)
{
    // Uncompressed (65 bytes): not the defined form.
    const CPubKey uncompressed = MakeKey(0x11, /*compressed=*/false).GetPubKey();
    BOOST_REQUIRE(uncompressed.size() == 65);
    const OKey from_uncompressed(uncompressed);
    BOOST_CHECK_EQUAL(from_uncompressed.GetAlgorithm(), O_KEY_ALG_SECP256K1);
    BOOST_CHECK(!from_uncompressed.IsValid());
    BOOST_CHECK(!from_uncompressed.GetPubKey().IsValid());

    const CPubKey pubkey = MakeKey(0x11).GetPubKey();
    std::vector<unsigned char> bytes(pubkey.begin(), pubkey.end());

    std::vector<unsigned char> short_key(bytes.begin(), bytes.end() - 1);
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1, short_key).IsValid());
    std::vector<unsigned char> long_key = bytes;
    long_key.push_back(0x00);
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1, long_key).IsValid());
    std::vector<unsigned char> bad_header = bytes;
    bad_header[0] = 0x04;
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1, bad_header).IsValid());
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1, {}).IsValid());
    // A label with no key bytes is malformed, not the unset key.
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1, {}).IsNull());
}

BOOST_AUTO_TEST_CASE(okey_unknown_algorithm_parses_but_is_refused)
{
    // A key far longer than a CPubKey can hold (the size of a post-quantum key) under an
    // undefined label: the format carries it, the node refuses it.
    std::vector<unsigned char> big(1312);
    for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<unsigned char>(i * 7 + 1);
    const OKey okey(0x02, big);
    BOOST_CHECK(!okey.IsKnownAlgorithm());
    BOOST_CHECK(!okey.IsValid());
    BOOST_CHECK(!okey.GetPubKey().IsValid());

    const std::vector<unsigned char> ser = Ser(okey);
    BOOST_CHECK_EQUAL(ser.size(), 1 + 3 + big.size()); // label, 3-byte compact size, bytes
    OKey back;
    BOOST_REQUIRE(RoundTrip(okey, back));
    BOOST_CHECK(back == okey);
    BOOST_CHECK_EQUAL(back.GetAlgorithm(), uint8_t{0x02});
    BOOST_CHECK(back.GetBytes() == big);

    const uint256 hash = uint256::ONE;
    BOOST_CHECK(!okey.Verify(hash, std::vector<unsigned char>(64, 0x01)));
}

BOOST_AUTO_TEST_CASE(okey_verify_follows_the_label)
{
    const CKey key = MakeKey(0x22);
    const CPubKey pubkey = key.GetPubKey();
    const OKey okey(pubkey);
    const uint256 hash = uint256::ONE;

    std::vector<unsigned char> sig;
    BOOST_REQUIRE(key.Sign(hash, sig));
    BOOST_CHECK(okey.Verify(hash, sig));

    // Wrong hash, wrong key, damaged signature.
    BOOST_CHECK(!okey.Verify(uint256::ZERO, sig));
    BOOST_CHECK(!OKey(MakeKey(0x33).GetPubKey()).Verify(hash, sig));
    std::vector<unsigned char> damaged = sig;
    damaged.back() ^= 0x01;
    BOOST_CHECK(!okey.Verify(hash, damaged));
    BOOST_CHECK(!okey.Verify(hash, {}));

    // The same key bytes under any other label verify nothing, even a signature that is
    // good for the secp256k1 key.
    for (const uint8_t alg : {uint8_t{0x00}, uint8_t{0x02}, uint8_t{0x7f}, uint8_t{0xff}}) {
        BOOST_CHECK(!Relabel(okey, alg).Verify(hash, sig));
    }
}

BOOST_AUTO_TEST_CASE(okey_compare)
{
    const OKey a(MakeKey(0x11).GetPubKey());
    const OKey b(MakeKey(0x22).GetPubKey());
    BOOST_CHECK(a == a);
    BOOST_CHECK(a != b);
    BOOST_CHECK(a != Relabel(a, 0x02));
    BOOST_CHECK(a < Relabel(a, 0x02));
    BOOST_CHECK(!(Relabel(a, 0x02) < a));
    BOOST_CHECK((a < b) != (b < a));
}

BOOST_AUTO_TEST_CASE(message_formats_carry_the_label)
{
    const CPubKey pubkey = MakeKey(0x44).GetPubKey();

    const CUserVerificationData uv = MakeUserVerification(pubkey);
    BOOST_CHECK(uv.IsValid());
    CheckMessage(uv, pubkey, [](CUserVerificationData& m) -> OKey& { return m.o_pubkey; });

    const CWaterPriceMeasurementData wp = MakeWaterPrice(pubkey);
    BOOST_CHECK(wp.IsValid());
    CheckMessage(wp, pubkey, [](CWaterPriceMeasurementData& m) -> OKey& { return m.measurer; });

    const CExchangeRateMeasurementData er = MakeExchangeRate(pubkey);
    BOOST_CHECK(er.IsValid());
    CheckMessage(er, pubkey, [](CExchangeRateMeasurementData& m) -> OKey& { return m.measurer; });

    const CMeasurementValidationData mv = MakeValidation(pubkey);
    BOOST_CHECK(mv.IsValid());
    CheckMessage(mv, pubkey, [](CMeasurementValidationData& m) -> OKey& { return m.validator; });

    const CMeasurementInviteData mi = MakeInvite(pubkey);
    BOOST_CHECK(mi.IsValid());
    CheckMessage(mi, pubkey, [](CMeasurementInviteData& m) -> OKey& { return m.invited_user; });
}

BOOST_AUTO_TEST_CASE(user_verification_signature_binds_the_label)
{
    const CKey user_key = MakeKey(0x55);
    CUserVerificationData msg = MakeUserVerification(user_key.GetPubKey());

    std::vector<unsigned char> sig;
    BOOST_REQUIRE(user_key.Sign(msg.GetHash(), sig));
    msg.user_sig = sig;
    BOOST_CHECK(msg.o_pubkey.Verify(msg.GetHash(), msg.user_sig));

    // Relabel the key and keep the signature: the hash that was signed is no longer the
    // message's hash, so the signature fails even for a checker that would read the bytes
    // as the secp256k1 key they are.
    CUserVerificationData relabelled = msg;
    relabelled.o_pubkey = Relabel(msg.o_pubkey, 0x02);
    BOOST_CHECK(relabelled.GetHash() != msg.GetHash());
    BOOST_CHECK(!user_key.GetPubKey().Verify(relabelled.GetHash(), relabelled.user_sig));
    BOOST_CHECK(!relabelled.o_pubkey.Verify(relabelled.GetHash(), relabelled.user_sig));
    BOOST_CHECK(!relabelled.IsValid());
}

BOOST_AUTO_TEST_CASE(identity_provider_record_carries_the_label)
{
    const CKey provider_key = MakeKey(0x66);
    const CPubKey pubkey = provider_key.GetPubKey();
    const OConsensus::IdentityProvider provider("kyc_usa", pubkey, "KYC USA");
    BOOST_CHECK(provider.IsValid());
    BOOST_CHECK_EQUAL(provider.public_key.GetAlgorithm(), O_KEY_ALG_SECP256K1);

    OConsensus::IdentityProvider back;
    BOOST_REQUIRE(RoundTrip(provider, back));
    BOOST_CHECK(back.public_key == provider.public_key);
    BOOST_CHECK(back.public_key.GetPubKey() == pubkey);
    BOOST_CHECK(back.IsValid());

    // The provider's signature is checked under the algorithm of the registered key.
    const uint256 hash = uint256::ONE;
    std::vector<unsigned char> sig;
    BOOST_REQUIRE(provider_key.Sign(hash, sig));
    BOOST_CHECK(back.public_key.Verify(hash, sig));

    OConsensus::IdentityProvider other = provider;
    other.public_key = Relabel(provider.public_key, 0x02);
    BOOST_CHECK(!other.IsValid());
    BOOST_CHECK(!other.public_key.Verify(hash, sig));

    // A provider registered without a key (the built-in defaults) holds the unset key.
    const OConsensus::IdentityProvider no_key("brightid", CPubKey(), "BrightID");
    BOOST_CHECK(no_key.public_key.IsNull());
    BOOST_CHECK(!no_key.IsValid());
}

BOOST_AUTO_TEST_SUITE_END()
