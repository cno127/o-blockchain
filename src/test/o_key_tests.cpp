// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// The "which algorithm" byte of the public keys carried by O messages (primitives/o_key.h).

#include <consensus/identity_provider_registry.h>
#include <consensus/o_tx_validation.h>
#include <consensus/params.h>
#include <crypto/mldsa44.h>
#include <key.h>
#include <primitives/o_key.h>
#include <primitives/o_transactions.h>
#include <pubkey.h>
#include <streams.h>
#include <test/o_mldsa44_vectors.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <exception>
#include <span>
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
/** A hybrid key: the secp256k1 key followed by an ML-DSA-44 key of the vectors file. */
OKey MakeHybridKey(const CPubKey& ecdsa_key, const char* mldsa_key_hex = O_HYBRID_MLDSA_PK_1)
{
    std::vector<unsigned char> bytes(ecdsa_key.begin(), ecdsa_key.end());
    const std::vector<unsigned char> mldsa_key = ParseHex(mldsa_key_hex);
    bytes.insert(bytes.end(), mldsa_key.begin(), mldsa_key.end());
    return OKey(O_KEY_ALG_SECP256K1_MLDSA44, bytes);
}

/** A hybrid signature: the DER ECDSA signature of hash made here, followed by an ML-DSA-44 signature of the vectors file. */
std::vector<unsigned char> MakeHybridSig(const CKey& ecdsa_key, const uint256& hash, const char* mldsa_sig_hex)
{
    std::vector<unsigned char> sig;
    BOOST_REQUIRE(ecdsa_key.Sign(hash, sig));
    const std::vector<unsigned char> mldsa_sig = ParseHex(mldsa_sig_hex);
    sig.insert(sig.end(), mldsa_sig.begin(), mldsa_sig.end());
    return sig;
}

/** The hash the O_HYBRID_SIG_MSG_* signatures of the vectors file were made over. */
uint256 FixtureMessageHash()
{
    const std::vector<unsigned char> bytes = ParseHex(O_HYBRID_MSG_HASH);
    return uint256(std::span<const unsigned char>(bytes));
}

Consensus::OLaunchIdentityProvider MakeLaunchProvider(const std::string& id, const OKey& key)
{
    Consensus::OLaunchIdentityProvider p;
    p.id = id;
    p.name = "Test provider " + id;
    p.key = key.GetBytes();
    return p;
}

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

    // A well-formed hybrid key is an identity provider's kind of key, not a user's: the message is invalid.
    T with_hybrid = msg;
    key(with_hybrid) = MakeHybridKey(pubkey);
    BOOST_CHECK(key(with_hybrid).IsValid());
    BOOST_CHECK(!with_hybrid.IsValid());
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
    // undefined label (0x03): the format carries it, the node refuses it.
    std::vector<unsigned char> big(1312);
    for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<unsigned char>(i * 7 + 1);
    const OKey okey(0x03, big);
    BOOST_CHECK(!okey.IsKnownAlgorithm());
    BOOST_CHECK(!okey.IsValid());
    BOOST_CHECK(!okey.GetPubKey().IsValid());

    const std::vector<unsigned char> ser = Ser(okey);
    BOOST_CHECK_EQUAL(ser.size(), 1 + 3 + big.size()); // label, 3-byte compact size, bytes
    OKey back;
    BOOST_REQUIRE(RoundTrip(okey, back));
    BOOST_CHECK(back == okey);
    BOOST_CHECK_EQUAL(back.GetAlgorithm(), uint8_t{0x03});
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
    const OKey hybrid = MakeHybridKey(provider_key.GetPubKey());
    const OConsensus::IdentityProvider provider("kyc_usa", hybrid, "KYC USA");
    BOOST_CHECK(provider.IsValid());
    BOOST_CHECK_EQUAL(provider.public_key.GetAlgorithm(), O_KEY_ALG_SECP256K1_MLDSA44);

    OConsensus::IdentityProvider back;
    BOOST_REQUIRE(RoundTrip(provider, back));
    BOOST_CHECK(back.public_key == provider.public_key);
    BOOST_CHECK(back.IsValid());

    // From block 0 a provider key is hybrid only: a record with a secp256k1 key alone is not valid,
    // even though the key itself is a good secp256k1 key.
    const OConsensus::IdentityProvider ecdsa_only("kyc_usa", provider_key.GetPubKey(), "KYC USA");
    BOOST_CHECK(ecdsa_only.public_key.IsValid());
    BOOST_CHECK(!ecdsa_only.IsValid());

    // The same bytes under another label, or under no label.
    OConsensus::IdentityProvider other = provider;
    other.public_key = Relabel(provider.public_key, O_KEY_ALG_SECP256K1);
    BOOST_CHECK(!other.IsValid());
    other.public_key = Relabel(provider.public_key, 0x03);
    BOOST_CHECK(!other.IsValid());

    // A provider registered without a key (the built-in defaults) holds the unset key.
    const OConsensus::IdentityProvider no_key("brightid", CPubKey(), "BrightID");
    BOOST_CHECK(no_key.public_key.IsNull());
    BOOST_CHECK(!no_key.IsValid());
}

BOOST_AUTO_TEST_CASE(mldsa44_nist_vectors)
{
    // The 15 ML-DSA-44 signature verification vectors of NIST (ACVP, external interface, pure, with context).
    int accepted = 0;
    int refused = 0;
    for (const OMldsa44NistVector& v : O_MLDSA44_NIST_VECTORS) {
        const std::vector<unsigned char> pk = ParseHex(v.pk);
        const std::vector<unsigned char> msg = ParseHex(v.message);
        const std::vector<unsigned char> ctx = ParseHex(v.context);
        const std::vector<unsigned char> sig = ParseHex(v.signature);
        const bool ok = mldsa44::Verify(pk, msg, ctx, sig);
        BOOST_CHECK_EQUAL(ok, v.passes);
        if (ok) ++accepted; else ++refused;
    }
    BOOST_CHECK_EQUAL(accepted, 3);
    BOOST_CHECK_EQUAL(refused, 12);

    // Around one vector that verifies: every size is exact, and one changed bit anywhere fails.
    const OMldsa44NistVector& v = O_MLDSA44_NIST_VECTORS[0];
    const std::vector<unsigned char> pk = ParseHex(v.pk);
    const std::vector<unsigned char> msg = ParseHex(v.message);
    const std::vector<unsigned char> ctx = ParseHex(v.context);
    const std::vector<unsigned char> sig = ParseHex(v.signature);
    BOOST_REQUIRE(v.passes);
    BOOST_CHECK_EQUAL(pk.size(), mldsa44::PUBLIC_KEY_SIZE);
    BOOST_CHECK_EQUAL(sig.size(), mldsa44::SIGNATURE_SIZE);
    BOOST_REQUIRE(mldsa44::Verify(pk, msg, ctx, sig));

    std::vector<unsigned char> x = pk;
    x.pop_back();
    BOOST_CHECK(!mldsa44::Verify(x, msg, ctx, sig));
    x = pk;
    x.push_back(0x00);
    BOOST_CHECK(!mldsa44::Verify(x, msg, ctx, sig));
    x = sig;
    x.pop_back();
    BOOST_CHECK(!mldsa44::Verify(pk, msg, ctx, x));
    x = sig;
    x.push_back(0x00);
    BOOST_CHECK(!mldsa44::Verify(pk, msg, ctx, x));
    BOOST_CHECK(!mldsa44::Verify(pk, msg, ctx, {}));
    BOOST_CHECK(!mldsa44::Verify({}, msg, ctx, sig));
    BOOST_CHECK(!mldsa44::Verify(pk, msg, std::vector<unsigned char>(256, 0x41), sig));

    for (const size_t pos : {size_t{0}, size_t{31}, size_t{32}, size_t{1000}, sig.size() - 1}) {
        x = sig;
        x[pos] ^= 0x01;
        BOOST_CHECK(!mldsa44::Verify(pk, msg, ctx, x));
    }
    for (const size_t pos : {size_t{0}, size_t{32}, pk.size() - 1}) {
        x = pk;
        x[pos] ^= 0x01;
        BOOST_CHECK(!mldsa44::Verify(x, msg, ctx, sig));
    }
    x = msg;
    x[0] ^= 0x01;
    BOOST_CHECK(!mldsa44::Verify(pk, x, ctx, sig));
    x = ctx;
    x.back() ^= 0x01;
    BOOST_CHECK(!mldsa44::Verify(pk, msg, x, sig));
    BOOST_CHECK(!mldsa44::Verify(pk, msg, {}, sig));
}

BOOST_AUTO_TEST_CASE(okey_hybrid_form)
{
    const CPubKey ecdsa = MakeKey(0x66).GetPubKey();
    const OKey hybrid = MakeHybridKey(ecdsa);
    BOOST_CHECK_EQUAL(hybrid.GetAlgorithm(), uint8_t{0x02});
    BOOST_CHECK_EQUAL(hybrid.GetBytes().size(), size_t{33 + 1312});
    BOOST_CHECK_EQUAL(O_KEY_HYBRID_KEY_SIZE, size_t{1345});
    BOOST_CHECK(hybrid.IsKnownAlgorithm());
    BOOST_CHECK(hybrid.IsValid());

    // Whose key it may be: a hybrid key is a provider's, a secp256k1 key is a user's, never the reverse.
    BOOST_CHECK(hybrid.IsProviderKey());
    BOOST_CHECK(!hybrid.IsUserKey());
    const OKey user(ecdsa);
    BOOST_CHECK(user.IsUserKey());
    BOOST_CHECK(!user.IsProviderKey());
    BOOST_CHECK(!OKey().IsUserKey());
    BOOST_CHECK(!OKey().IsProviderKey());
    BOOST_CHECK(!OKey(0x03, hybrid.GetBytes()).IsProviderKey());
    BOOST_CHECK(!OKey(0x03, user.GetBytes()).IsUserKey());

    // It is not a CPubKey.
    BOOST_CHECK(!hybrid.GetPubKey().IsValid());

    // On the wire: 0x02, compact size of 1,345 (3 bytes), the bytes.
    const std::vector<unsigned char> ser = Ser(hybrid);
    BOOST_CHECK_EQUAL(ser.size(), size_t{1 + 3 + 1345});
    BOOST_CHECK_EQUAL(ser[0], uint8_t{0x02});
    OKey back;
    BOOST_REQUIRE(RoundTrip(hybrid, back));
    BOOST_CHECK(back == hybrid);
    BOOST_CHECK(back.IsProviderKey());

    // Malformed: one byte short or long, the ML-DSA key alone, the secp256k1 key alone, a bad first byte.
    std::vector<unsigned char> bytes = hybrid.GetBytes();
    bytes.pop_back();
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1_MLDSA44, bytes).IsValid());
    bytes = hybrid.GetBytes();
    bytes.push_back(0x00);
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1_MLDSA44, bytes).IsValid());
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1_MLDSA44, ParseHex(O_HYBRID_MLDSA_PK_1)).IsValid());
    BOOST_CHECK(!Relabel(user, O_KEY_ALG_SECP256K1_MLDSA44).IsValid());
    BOOST_CHECK(!Relabel(hybrid, O_KEY_ALG_SECP256K1).IsValid());
    bytes = hybrid.GetBytes();
    bytes[0] = 0x04;
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1_MLDSA44, bytes).IsValid());
    BOOST_CHECK(!OKey(O_KEY_ALG_SECP256K1_MLDSA44, {}).IsValid());
}

BOOST_AUTO_TEST_CASE(okey_hybrid_verify_needs_both_signatures)
{
    const CKey ecdsa_key = MakeKey(0x66);
    const CKey other_ecdsa_key = MakeKey(0x67);
    const OKey hybrid = MakeHybridKey(ecdsa_key.GetPubKey());
    const uint256 hash = FixtureMessageHash();

    // Both signatures good.
    const std::vector<unsigned char> good = MakeHybridSig(ecdsa_key, hash, O_HYBRID_SIG_MSG_OK);
    BOOST_CHECK(good.size() > mldsa44::SIGNATURE_SIZE);
    BOOST_CHECK(hybrid.Verify(hash, good));
    BOOST_CHECK(hybrid.Verify(uint256::ONE, MakeHybridSig(ecdsa_key, uint256::ONE, O_HYBRID_SIG_ONE_OK)));

    // Good ML-DSA signature, ECDSA signature of another key / over another hash / damaged / missing.
    BOOST_CHECK(!hybrid.Verify(hash, MakeHybridSig(other_ecdsa_key, hash, O_HYBRID_SIG_MSG_OK)));
    BOOST_CHECK(!hybrid.Verify(hash, MakeHybridSig(ecdsa_key, uint256::ONE, O_HYBRID_SIG_MSG_OK)));
    std::vector<unsigned char> x = good;
    x[8] ^= 0x01;
    BOOST_CHECK(!hybrid.Verify(hash, x));
    BOOST_CHECK(!hybrid.Verify(hash, ParseHex(O_HYBRID_SIG_MSG_OK)));

    // Good ECDSA signature, ML-DSA signature over another hash / of another key / with another context /
    // with no context / damaged / missing.
    BOOST_CHECK(!hybrid.Verify(hash, MakeHybridSig(ecdsa_key, hash, O_HYBRID_SIG_ONE_OK)));
    BOOST_CHECK(!hybrid.Verify(hash, MakeHybridSig(ecdsa_key, hash, O_HYBRID_SIG_MSG_OTHER_KEY)));
    BOOST_CHECK(!hybrid.Verify(hash, MakeHybridSig(ecdsa_key, hash, O_HYBRID_SIG_MSG_OTHER_CONTEXT)));
    BOOST_CHECK(!hybrid.Verify(hash, MakeHybridSig(ecdsa_key, hash, O_HYBRID_SIG_MSG_EMPTY_CONTEXT)));
    x = good;
    x.back() ^= 0x01;
    BOOST_CHECK(!hybrid.Verify(hash, x));
    x = good;
    x[x.size() - mldsa44::SIGNATURE_SIZE] ^= 0x01;
    BOOST_CHECK(!hybrid.Verify(hash, x));
    std::vector<unsigned char> ecdsa_sig;
    BOOST_REQUIRE(ecdsa_key.Sign(hash, ecdsa_sig));
    BOOST_CHECK(!hybrid.Verify(hash, ecdsa_sig));
    BOOST_CHECK(!hybrid.Verify(hash, {}));

    // The other order, a byte added in front, a byte added at the end, a byte removed.
    x = ParseHex(O_HYBRID_SIG_MSG_OK);
    x.insert(x.end(), ecdsa_sig.begin(), ecdsa_sig.end());
    BOOST_CHECK(!hybrid.Verify(hash, x));
    x = good;
    x.insert(x.begin(), 0x00);
    BOOST_CHECK(!hybrid.Verify(hash, x));
    x = good;
    x.push_back(0x00);
    BOOST_CHECK(!hybrid.Verify(hash, x));
    x = good;
    x.pop_back();
    BOOST_CHECK(!hybrid.Verify(hash, x));

    // More than 72 bytes in front of the ML-DSA signature are never read as an ECDSA signature.
    x = std::vector<unsigned char>(73, 0x30);
    const std::vector<unsigned char> mldsa_sig = ParseHex(O_HYBRID_SIG_MSG_OK);
    x.insert(x.end(), mldsa_sig.begin(), mldsa_sig.end());
    BOOST_CHECK(!hybrid.Verify(hash, x));

    // The pairing matters: the right ML-DSA key with another secp256k1 key, and the reverse.
    BOOST_CHECK(!MakeHybridKey(other_ecdsa_key.GetPubKey()).Verify(hash, good));
    BOOST_CHECK(!MakeHybridKey(ecdsa_key.GetPubKey(), O_HYBRID_MLDSA_PK_2).Verify(hash, good));
    BOOST_CHECK(MakeHybridKey(ecdsa_key.GetPubKey(), O_HYBRID_MLDSA_PK_2).Verify(hash, MakeHybridSig(ecdsa_key, hash, O_HYBRID_SIG_MSG_OTHER_KEY)));

    // The hybrid key bytes under the secp256k1 label are not a key at all.
    BOOST_CHECK(!Relabel(hybrid, O_KEY_ALG_SECP256K1).Verify(hash, ecdsa_sig));
    BOOST_CHECK(!Relabel(hybrid, O_KEY_ALG_SECP256K1).Verify(hash, good));
    BOOST_CHECK(OKey(ecdsa_key.GetPubKey()).Verify(hash, ecdsa_sig));
}

BOOST_AUTO_TEST_CASE(launch_providers_come_from_the_chain_parameters)
{
    const CKey ecdsa_key = MakeKey(0x66);
    const OKey hybrid = MakeHybridKey(ecdsa_key.GetPubKey());
    const uint256 hash = FixtureMessageHash();
    const std::vector<unsigned char> good = MakeHybridSig(ecdsa_key, hash, O_HYBRID_SIG_MSG_OK);
    std::vector<unsigned char> ecdsa_sig;
    BOOST_REQUIRE(ecdsa_key.Sign(hash, ecdsa_sig));

    // No launch provider (every network today): nothing is whitelisted, no approval verifies.
    {
        OConsensus::IdentityProviderRegistry reg;
        BOOST_CHECK(reg.LoadLaunchProviders({}));
        BOOST_CHECK(!reg.IsProviderWhitelisted("kyc_usa"));
        BOOST_CHECK(!reg.IsProviderWhitelisted("brightid"));
        BOOST_CHECK(!reg.VerifyProviderSignature("kyc_usa", hash, good));
        BOOST_CHECK(reg.GetActiveProviders().empty());
    }

    // A launch provider is registered, active and whitelisted, and its approval needs both signatures.
    {
        OConsensus::IdentityProviderRegistry reg;
        BOOST_REQUIRE(reg.LoadLaunchProviders({MakeLaunchProvider("kyc_usa", hybrid)}));
        BOOST_CHECK(reg.IsProviderRegistered("kyc_usa"));
        BOOST_CHECK(reg.IsProviderWhitelisted("kyc_usa"));
        BOOST_REQUIRE(reg.GetProviderPublicKey("kyc_usa").has_value());
        BOOST_CHECK(*reg.GetProviderPublicKey("kyc_usa") == hybrid);
        BOOST_CHECK_EQUAL(reg.GetActiveProviders().size(), size_t{1});
        BOOST_CHECK(reg.VerifyProviderSignature("kyc_usa", hash, good));
        BOOST_CHECK(!reg.VerifyProviderSignature("kyc_usa", hash, ecdsa_sig));
        BOOST_CHECK(!reg.VerifyProviderSignature("kyc_usa", hash, ParseHex(O_HYBRID_SIG_MSG_OK)));
        BOOST_CHECK(!reg.VerifyProviderSignature("kyc_usa", uint256::ONE, good));
        BOOST_CHECK(!reg.VerifyProviderSignature("kyc_fra", hash, good));
        BOOST_CHECK(!reg.IsProviderWhitelisted("kyc_fra"));
        // The same list a second time is refused (already registered with a key).
        BOOST_CHECK(!reg.LoadLaunchProviders({MakeLaunchProvider("kyc_usa", hybrid)}));
    }

    // A built-in entry without a key can be given one by the list.
    {
        OConsensus::IdentityProviderRegistry reg;
        BOOST_CHECK(!reg.IsProviderRegistered("brightid"));
        BOOST_REQUIRE(reg.LoadLaunchProviders({MakeLaunchProvider("brightid", hybrid)}));
        BOOST_CHECK(reg.IsProviderRegistered("brightid"));
        BOOST_CHECK(reg.IsProviderWhitelisted("brightid"));
        BOOST_CHECK(reg.VerifyProviderSignature("brightid", hash, good));
    }

    // All or nothing: one bad entry (key one byte short, secp256k1 key alone, no id, id listed twice) loads nothing.
    {
        OConsensus::IdentityProviderRegistry reg;
        Consensus::OLaunchIdentityProvider short_key = MakeLaunchProvider("kyc_fra", hybrid);
        short_key.key.pop_back();
        BOOST_CHECK(!reg.LoadLaunchProviders({MakeLaunchProvider("kyc_usa", hybrid), short_key}));
        BOOST_CHECK(!reg.IsProviderRegistered("kyc_usa"));
        BOOST_CHECK(!reg.IsProviderWhitelisted("kyc_usa"));
        BOOST_CHECK(!reg.LoadLaunchProviders({MakeLaunchProvider("kyc_usa", OKey(ecdsa_key.GetPubKey()))}));
        BOOST_CHECK(!reg.LoadLaunchProviders({MakeLaunchProvider("", hybrid)}));
        BOOST_CHECK(!reg.LoadLaunchProviders({MakeLaunchProvider("kyc_usa", hybrid), MakeLaunchProvider("kyc_usa", hybrid)}));
        BOOST_CHECK(!reg.IsProviderRegistered("kyc_usa"));
        BOOST_CHECK(reg.GetActiveProviders().empty());
    }

    // The older entry points keep the same rule: a provider with a secp256k1 key alone is not registered.
    {
        OConsensus::IdentityProviderRegistry reg;
        BOOST_CHECK(!reg.RegisterProvider(OConsensus::IdentityProvider("kyc_usa", ecdsa_key.GetPubKey(), "KYC USA")));
        BOOST_CHECK(reg.RegisterProvider(OConsensus::IdentityProvider("kyc_usa", hybrid, "KYC USA")));
        // Registered is not whitelisted.
        BOOST_CHECK(!reg.IsProviderWhitelisted("kyc_usa"));
        BOOST_CHECK(reg.AddToWhitelist("kyc_usa"));
        // A record replaced by one with a secp256k1 key alone verifies nothing, even a good ECDSA signature.
        BOOST_CHECK(reg.UpdateProvider("kyc_usa", OConsensus::IdentityProvider("kyc_usa", ecdsa_key.GetPubKey(), "KYC USA")));
        BOOST_CHECK(!reg.VerifyProviderSignature("kyc_usa", hash, ecdsa_sig));
        BOOST_CHECK(!reg.VerifyProviderSignature("kyc_usa", hash, good));
    }
}

BOOST_AUTO_TEST_CASE(user_verification_approval_is_checked_with_the_hybrid_key)
{
    // The node's check of provider_sig (ValidateProviderSignature) against the registry the node uses.
    const CKey provider_key = MakeKey(0x66);
    const OKey hybrid = MakeHybridKey(provider_key.GetPubKey());
    CUserVerificationData msg = MakeUserVerification(MakeKey(0x55).GetPubKey());
    const uint256 hash = msg.GetHash();
    // The ML-DSA signatures of the vectors file were made over this hash: a change of what GetHash() covers shows here.
    BOOST_REQUIRE(hash == FixtureMessageHash());
    const std::vector<unsigned char> good = MakeHybridSig(provider_key, hash, O_HYBRID_SIG_MSG_OK);
    std::vector<unsigned char> ecdsa_sig;
    BOOST_REQUIRE(provider_key.Sign(hash, ecdsa_sig));

    // Before the provider exists: refused.
    msg.provider_sig = good;
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));

    OConsensus::IdentityProviderRegistry& reg = OConsensus::g_identity_provider_registry;
    BOOST_REQUIRE(reg.LoadLaunchProviders({MakeLaunchProvider("kyc_usa", hybrid)}));

    BOOST_CHECK(OConsensus::ValidateProviderSignature(msg));

    // Registered and active is not enough: off the whitelist the same approval is refused.
    BOOST_REQUIRE(reg.RemoveFromWhitelist("kyc_usa"));
    BOOST_CHECK(reg.IsProviderRegistered("kyc_usa"));
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));
    BOOST_REQUIRE(reg.AddToWhitelist("kyc_usa"));
    BOOST_CHECK(OConsensus::ValidateProviderSignature(msg));

    // One signature of the two is not enough.
    msg.provider_sig = ecdsa_sig;
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));
    msg.provider_sig = ParseHex(O_HYBRID_SIG_MSG_OK);
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));
    msg.provider_sig = MakeHybridSig(provider_key, hash, O_HYBRID_SIG_MSG_OTHER_CONTEXT);
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));
    msg.provider_sig = MakeHybridSig(MakeKey(0x67), hash, O_HYBRID_SIG_MSG_OK);
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));
    msg.provider_sig = {};
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));

    // The approval covers the message: another user id is another hash.
    msg.provider_sig = good;
    CUserVerificationData other_user = msg;
    other_user.user_id = "user-2";
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(other_user));
    // ... and names its provider: the same approval under another provider id is refused.
    CUserVerificationData other_provider = msg;
    other_provider.identity_provider = "kyc_fra";
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(other_provider));

    // A record replaced by a secp256k1 key alone no longer approves anything, even with a good ECDSA signature.
    BOOST_REQUIRE(reg.UpdateProvider("kyc_usa", OConsensus::IdentityProvider("kyc_usa", provider_key.GetPubKey(), "KYC USA")));
    msg.provider_sig = ecdsa_sig;
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));
    msg.provider_sig = good;
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));

    // Leave the node's registry as it was found: no active, whitelisted test provider.
    BOOST_CHECK(reg.RemoveFromWhitelist("kyc_usa"));
    BOOST_CHECK(reg.RemoveProvider("kyc_usa"));
    msg.provider_sig = good;
    BOOST_CHECK(!OConsensus::ValidateProviderSignature(msg));
}

BOOST_AUTO_TEST_SUITE_END()
