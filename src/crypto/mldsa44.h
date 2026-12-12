// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CRYPTO_MLDSA44_H
#define BITCOIN_CRYPTO_MLDSA44_H

#include <cstddef>
#include <span>

/**
 * ML-DSA-44 (NIST FIPS 204) signature verification.
 *
 * Verification only: a node never signs with this algorithm. The code behind
 * it is in src/crypto/mldsa44/ (see the README there for its origin).
 */
namespace mldsa44 {

inline constexpr size_t PUBLIC_KEY_SIZE = 1312;
inline constexpr size_t SIGNATURE_SIZE = 2420;
inline constexpr size_t MAX_CONTEXT_SIZE = 255;

/**
 * FIPS 204 ML-DSA.Verify ("pure" variant, Algorithm 3) of sig over msg with
 * the context string ctx, under the public key pk.
 * False when a size is wrong (pk, sig, ctx over 255 bytes) or the signature does not verify.
 */
bool Verify(std::span<const unsigned char> pk,
            std::span<const unsigned char> msg,
            std::span<const unsigned char> ctx,
            std::span<const unsigned char> sig);

} // namespace mldsa44

#endif // BITCOIN_CRYPTO_MLDSA44_H
