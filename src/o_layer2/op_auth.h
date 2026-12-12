// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_O_LAYER2_OP_AUTH_H
#define BITCOIN_O_LAYER2_OP_AUTH_H

#include <o_layer2/payment_state.h>

/**
 * O Layer 2 PROTOTYPE, second part: the check of the key and the signature an operation carries.
 *
 * Kept apart from payment_state.cpp because it is the one place of the library that needs the curve code.
 * The form is the one of Layer 1 messages (an algorithm byte + the key bytes, an ECDSA signature in DER): the
 * algorithm byte is carried as data here, and this file is the place where the Layer 1 key type (OKey,
 * primitives/o_key.h) takes over once it is merged. A key of another algorithm (a longer, post-quantum one) is a new
 * value of the byte and a new case in the two functions; the batch format already carries the lengths.
 */
namespace o_layer2 {

/**
 * Form only, no curve arithmetic on the key: a known algorithm, a 33-byte compressed key, and a signature in strict
 * DER (the rules of BIP 66, without a hash-type byte) with a low S. With these rules a signature (r, s) has one byte
 * form, so nobody but the key's holder can change the bytes of a batch without changing what it does.
 */
bool IsAuthWellFormed(const OpAuth& auth);

/** Whether `auth.sig` is the signature of `hash` by `auth.key`. False for a key that is not on the curve. */
bool VerifyAuth(const OpAuth& auth, const Hash256& hash);

} // namespace o_layer2

#endif // BITCOIN_O_LAYER2_OP_AUTH_H
