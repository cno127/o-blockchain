// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_PRIMITIVES_O_KEY_H
#define BITCOIN_PRIMITIVES_O_KEY_H

#include <pubkey.h>
#include <serialize.h>
#include <uint256.h>

#include <cstdint>
#include <utility>
#include <vector>

/**
 * Signature algorithm identifiers for the public keys carried by O messages.
 *
 * Every public key in an O message (and in the identity provider record) is
 * labelled with one of these bytes, so that another algorithm can be added
 * later as a new value instead of a new message format.
 *
 * Only O_KEY_ALG_SECP256K1 is defined. Every other value makes the key, and
 * the message that carries it, invalid. Giving a new value a meaning is a
 * consensus rule change.
 */
static constexpr uint8_t O_KEY_ALG_NONE = 0x00;      //!< no key / unset: never valid
static constexpr uint8_t O_KEY_ALG_SECP256K1 = 0x01; //!< secp256k1 ECDSA, 33-byte compressed public key

/**
 * A public key labelled with its signature algorithm.
 *
 * Serialized form:  algorithm (1 byte) | length (compact size) | key bytes
 *
 * The key bytes are not limited to the 65 bytes a CPubKey can hold, so the
 * format can carry the key of an algorithm that does not exist here yet.
 * Such a key parses and round-trips, but IsValid() and Verify() refuse it.
 *
 * A signature made with the key keeps its existing form (length | bytes,
 * a std::vector<unsigned char>): its algorithm is the one of the key it is
 * checked against, so it carries no byte of its own.
 *
 * The algorithm byte is part of the serialized key, so it is covered by
 * every message hash that includes the key: a signature cannot be moved to
 * the same key bytes under another label.
 *
 * Layer 2 (src/o_layer2, not on this branch): no authorization exists there
 * yet. Proposed rule for when it is added: an operation carries the OKey and
 * the signature of the acting account, and the 32-byte account id is the hash
 * of the serialized OKey (algorithm + key bytes).
 */
class OKey
{
private:
    uint8_t m_alg{O_KEY_ALG_NONE};
    std::vector<unsigned char> m_bytes;

public:
    OKey() = default;

    /** A secp256k1 key. An empty CPubKey gives the unset key. Implicit on purpose: existing callers hold a CPubKey. */
    OKey(const CPubKey& pubkey) // NOLINT(google-explicit-constructor)
    {
        if (pubkey.size() > 0) {
            m_alg = O_KEY_ALG_SECP256K1;
            m_bytes.assign(pubkey.begin(), pubkey.end());
        }
    }

    OKey(uint8_t alg, std::vector<unsigned char> bytes) : m_alg(alg), m_bytes(std::move(bytes)) {}

    uint8_t GetAlgorithm() const { return m_alg; }
    const std::vector<unsigned char>& GetBytes() const { return m_bytes; }

    /** True for the unset key (what a default-constructed message field holds). */
    bool IsNull() const { return m_alg == O_KEY_ALG_NONE && m_bytes.empty(); }

    /** Whether this node knows how to check a signature of this algorithm. */
    bool IsKnownAlgorithm() const { return m_alg == O_KEY_ALG_SECP256K1; }

    /**
     * Known algorithm and well-formed key bytes for it.
     * secp256k1: exactly 33 bytes starting with 0x02 or 0x03 (compressed form only).
     * Like CPubKey::IsValid(), this does not check that the point is on the curve; Verify() does.
     */
    bool IsValid() const
    {
        switch (m_alg) {
        case O_KEY_ALG_SECP256K1:
            return m_bytes.size() == CPubKey::COMPRESSED_SIZE && (m_bytes[0] == 0x02 || m_bytes[0] == 0x03);
        default:
            return false;
        }
    }

    /** The key as a CPubKey when it is a valid secp256k1 key, an empty (invalid) CPubKey otherwise. */
    CPubKey GetPubKey() const
    {
        if (m_alg != O_KEY_ALG_SECP256K1 || !IsValid()) return CPubKey();
        return CPubKey(m_bytes.begin(), m_bytes.end());
    }

    /** Check a signature over hash under this key's algorithm. Unknown algorithm or malformed key = false. */
    bool Verify(const uint256& hash, const std::vector<unsigned char>& sig) const
    {
        if (!IsValid()) return false;
        switch (m_alg) {
        case O_KEY_ALG_SECP256K1:
            return CPubKey(m_bytes.begin(), m_bytes.end()).Verify(hash, sig);
        default:
            return false;
        }
    }

    friend bool operator==(const OKey& a, const OKey& b) { return a.m_alg == b.m_alg && a.m_bytes == b.m_bytes; }
    friend bool operator!=(const OKey& a, const OKey& b) { return !(a == b); }
    friend bool operator<(const OKey& a, const OKey& b)
    {
        return a.m_alg < b.m_alg || (a.m_alg == b.m_alg && a.m_bytes < b.m_bytes);
    }

    SERIALIZE_METHODS(OKey, obj) { READWRITE(obj.m_alg, obj.m_bytes); }
};

#endif // BITCOIN_PRIMITIVES_O_KEY_H
