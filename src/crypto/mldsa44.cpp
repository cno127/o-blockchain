// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <crypto/mldsa44.h>

#include <cstdint>

extern "C" {
// crypto_sign_verify of src/crypto/mldsa44/verify.c (DILITHIUM_MODE 2 = ML-DSA-44).
int pqcrystals_dilithium2_ref_verify(const uint8_t* sig, size_t siglen,
                                     const uint8_t* m, size_t mlen,
                                     const uint8_t* ctx, size_t ctxlen,
                                     const uint8_t* pk);
}

namespace mldsa44 {

bool Verify(std::span<const unsigned char> pk,
            std::span<const unsigned char> msg,
            std::span<const unsigned char> ctx,
            std::span<const unsigned char> sig)
{
    if (pk.size() != PUBLIC_KEY_SIZE) return false;
    if (sig.size() != SIGNATURE_SIZE) return false;
    if (ctx.size() > MAX_CONTEXT_SIZE) return false;
    return pqcrystals_dilithium2_ref_verify(sig.data(), sig.size(),
                                            msg.data(), msg.size(),
                                            ctx.data(), ctx.size(),
                                            pk.data()) == 0;
}

} // namespace mldsa44
