// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// The signature format of O messages: what the O commands sign with
// (primitives/o_sign.h SignOMessageHash) must be what the node checks with
// (consensus/o_tx_validation.cpp, consensus/identity_provider_registry.cpp).

#include <consensus/identity_provider_registry.h>
#include <consensus/o_tx_validation.h>
#include <key.h>
#include <primitives/o_key.h>
#include <primitives/o_sign.h>
#include <primitives/o_transactions.h>
#include <pubkey.h>
#include <test/o_mldsa44_vectors.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

using namespace OTransactions;

namespace {

CKey MakeKey(unsigned char fill)
{
    std::vector<unsigned char> secret(32, fill);
    CKey key;
    key.Set(secret.begin(), secret.end(), /*fCompressedIn=*/true);
    return key;
}

/** A DER ECDSA signature: SEQUENCE tag, a length that matches, at most 72 bytes. */
bool LooksLikeDer(const std::vector<unsigned char>& sig)
{
    return sig.size() >= 8 && sig.size() <= 72 && sig[0] == 0x30 && static_cast<size_t>(sig[1]) == sig.size() - 2;
}

/** The form the O commands produced before this change: 65 bytes, recovery byte first. */
std::vector<unsigned char> CompactSignature(const CKey& key, const uint256& hash)
{
    std::vector<unsigned char> sig;
    BOOST_REQUIRE(key.SignCompact(hash, sig));
    BOOST_REQUIRE(sig.size() == 65U);
    return sig;
}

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
    return d;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(o_signature_format_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(the_signer_writes_der)
{
    const CKey key = MakeKey(0x41);
    std::vector<unsigned char> sig{0xde, 0xad};
    BOOST_REQUIRE(SignOMessageHash(key, uint256::ONE, sig));
    BOOST_CHECK(LooksLikeDer(sig));
    BOOST_CHECK(sig.size() != 65U);
    BOOST_CHECK(key.GetPubKey().Verify(uint256::ONE, sig));

    // a key that was never set signs nothing and leaves no bytes behind
    std::vector<unsigned char> none{0xde, 0xad};
    BOOST_CHECK(!SignOMessageHash(CKey(), uint256::ONE, none));
    BOOST_CHECK(none.empty());
}

// USER_VERIFY, user signature: signed the way `submituserverificationtx` signs,
// checked by the function the node runs on every USER_VERIFY message.
BOOST_AUTO_TEST_CASE(user_verification_signed_by_the_command_passes_the_node_check)
{
    const CKey user_key = MakeKey(0x55);
    CUserVerificationData msg = MakeUserVerification(user_key.GetPubKey());

    BOOST_REQUIRE(SignOMessageHash(user_key, msg.GetHash(), msg.user_sig));
    BOOST_CHECK(LooksLikeDer(msg.user_sig));
    BOOST_CHECK(msg.IsValid());
    BOOST_CHECK(OConsensus::ValidateUserSignature(msg));

    // signing does not move the hash: the signature fields are outside it
    CUserVerificationData unsigned_msg = MakeUserVerification(user_key.GetPubKey());
    BOOST_CHECK(unsigned_msg.GetHash() == msg.GetHash());

    // another key's signature, or a signature over another message, is refused
    CUserVerificationData other_signer = msg;
    BOOST_REQUIRE(SignOMessageHash(MakeKey(0x56), msg.GetHash(), other_signer.user_sig));
    BOOST_CHECK(!OConsensus::ValidateUserSignature(other_signer));
    CUserVerificationData other_message = msg;
    other_message.user_id = "user-2";
    BOOST_CHECK(!OConsensus::ValidateUserSignature(other_message));
}

// What the command wrote before this change: the node refuses it. This is the bug.
BOOST_AUTO_TEST_CASE(user_verification_with_a_compact_signature_is_refused_by_the_node)
{
    const CKey user_key = MakeKey(0x55);
    CUserVerificationData msg = MakeUserVerification(user_key.GetPubKey());
    msg.user_sig = CompactSignature(user_key, msg.GetHash());

    BOOST_CHECK(!LooksLikeDer(msg.user_sig));
    BOOST_CHECK(!OConsensus::ValidateUserSignature(msg));

    // the signature itself is a good one: the key can be recovered from it.
    // Only the form differs from what the node reads.
    CPubKey recovered;
    BOOST_REQUIRE(recovered.RecoverCompact(msg.GetHash(), msg.user_sig));
    BOOST_CHECK(recovered == user_key.GetPubKey());
}

// USER_VERIFY, provider signature: no command of this repository signs as a provider
// (the provider is outside the node). A provider key is hybrid (secp256k1 + ML-DSA-44,
// both must verify): the registry reads the secp256k1 part in the same DER form.
// The ML-DSA-44 part is a fixed signature of the vectors file, made over the fixed hash
// below, so only the form of the secp256k1 part varies in this case.
BOOST_AUTO_TEST_CASE(provider_signature_in_der_passes_the_registry_check)
{
    const CKey provider_key = MakeKey(0x66);
    const CKey user_key = MakeKey(0x55);
    const CPubKey provider_pubkey = provider_key.GetPubKey();
    std::vector<unsigned char> key_bytes(provider_pubkey.begin(), provider_pubkey.end());
    const std::vector<unsigned char> mldsa_key = ParseHex(O_HYBRID_MLDSA_PK_1);
    key_bytes.insert(key_bytes.end(), mldsa_key.begin(), mldsa_key.end());
    const OKey hybrid(O_KEY_ALG_SECP256K1_MLDSA44, key_bytes);
    OConsensus::IdentityProviderRegistry registry;
    BOOST_REQUIRE(registry.RegisterProvider(OConsensus::IdentityProvider("sigformat_test_provider", hybrid, "Signature format test")));
    // A provider record with a secp256k1 key alone is refused.
    BOOST_CHECK(!registry.RegisterProvider(OConsensus::IdentityProvider("sigformat_ecdsa_only", provider_pubkey, "Signature format test")));

    const std::vector<unsigned char> hash_bytes = ParseHex(O_HYBRID_MSG_HASH);
    const uint256 hash{std::span<const unsigned char>(hash_bytes)};
    const std::vector<unsigned char> mldsa_sig = ParseHex(O_HYBRID_SIG_MSG_OK);
    const auto with_mldsa = [&mldsa_sig](std::vector<unsigned char> ecdsa_part) {
        ecdsa_part.insert(ecdsa_part.end(), mldsa_sig.begin(), mldsa_sig.end());
        return ecdsa_part;
    };

    std::vector<unsigned char> der;
    BOOST_REQUIRE(SignOMessageHash(provider_key, hash, der));
    BOOST_CHECK(registry.VerifyProviderSignature("sigformat_test_provider", hash, with_mldsa(der)));

    // The compact form of the same key over the same hash is refused, and so are a DER
    // signature by another key and a DER signature without the ML-DSA-44 part.
    BOOST_CHECK(!registry.VerifyProviderSignature("sigformat_test_provider", hash, with_mldsa(CompactSignature(provider_key, hash))));
    std::vector<unsigned char> by_the_user;
    BOOST_REQUIRE(SignOMessageHash(user_key, hash, by_the_user));
    BOOST_CHECK(!registry.VerifyProviderSignature("sigformat_test_provider", hash, with_mldsa(by_the_user)));
    BOOST_CHECK(!registry.VerifyProviderSignature("sigformat_test_provider", hash, der));
}

// Measurements and validations: the node does not check these signatures yet (#19).
// KEY LEVEL ONLY: what the three commands now write verifies under the key the
// message carries, which is the check the node would run; the compact form does not.
BOOST_AUTO_TEST_CASE(measurement_and_validation_signatures_verify_under_the_message_key)
{
    const CKey key = MakeKey(0x77);
    const CPubKey pubkey = key.GetPubKey();

    CWaterPriceMeasurementData water = MakeWaterPrice(pubkey);
    BOOST_REQUIRE(SignOMessageHash(key, water.GetHash(), water.signature));
    BOOST_CHECK(water.IsValid());
    BOOST_CHECK(water.measurer.Verify(water.GetHash(), water.signature));
    BOOST_CHECK(!water.measurer.Verify(water.GetHash(), CompactSignature(key, water.GetHash())));

    CExchangeRateMeasurementData rate = MakeExchangeRate(pubkey);
    BOOST_REQUIRE(SignOMessageHash(key, rate.GetHash(), rate.signature));
    BOOST_CHECK(rate.IsValid());
    BOOST_CHECK(rate.measurer.Verify(rate.GetHash(), rate.signature));
    BOOST_CHECK(!rate.measurer.Verify(rate.GetHash(), CompactSignature(key, rate.GetHash())));

    CMeasurementValidationData validation = MakeValidation(pubkey);
    BOOST_REQUIRE(SignOMessageHash(key, validation.GetHash(), validation.signature));
    BOOST_CHECK(validation.IsValid());
    BOOST_CHECK(validation.validator.Verify(validation.GetHash(), validation.signature));
    BOOST_CHECK(!validation.validator.Verify(validation.GetHash(), CompactSignature(key, validation.GetHash())));

    // one message's signature does not carry over to another message
    BOOST_CHECK(water.GetHash() != rate.GetHash());
    BOOST_CHECK(!rate.measurer.Verify(rate.GetHash(), water.signature));
}

BOOST_AUTO_TEST_SUITE_END()
