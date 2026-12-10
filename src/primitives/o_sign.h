// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_PRIMITIVES_O_SIGN_H
#define BITCOIN_PRIMITIVES_O_SIGN_H

#include <key.h>
#include <uint256.h>

#include <vector>

namespace OTransactions {

/**
 * The one way an O message is signed with a secp256k1 key: ECDSA over the message
 * hash (the message's GetHash(), which leaves the signature fields out), in DER form.
 *
 * DER is the form the node checks: OKey::Verify and CPubKey::Verify parse a DER
 * signature (consensus/o_tx_validation.cpp ValidateUserSignature,
 * consensus/identity_provider_registry.cpp VerifyProviderSignature).
 *
 * Never CKey::SignCompact here: that is the 65-byte recoverable form (a recovery
 * byte, then R and S), which CPubKey::Verify refuses, so a message signed that
 * way cannot pass the node's check.
 *
 * Every O signer calls this function, so the format is decided in one place.
 */
[[nodiscard]] inline bool SignOMessageHash(const CKey& key, const uint256& hash, std::vector<unsigned char>& sig)
{
    sig.clear();
    return key.Sign(hash, sig);
}

} // namespace OTransactions

#endif // BITCOIN_PRIMITIVES_O_SIGN_H
