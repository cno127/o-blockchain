// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <o_layer2/op_auth.h>

#include <pubkey.h>
#include <uint256.h>

#include <cstddef>
#include <span>
#include <vector>

namespace o_layer2 {

namespace {

// 0x30 [total] 0x02 [len R] [R] 0x02 [len S] [S], R and S positive and without a needless leading zero.
bool IsStrictDer(const std::vector<uint8_t>& sig)
{
    if (sig.size() < 8 || sig.size() > 72) return false;
    if (sig[0] != 0x30) return false;
    if (sig[1] != sig.size() - 2) return false;
    const size_t len_r = sig[3];
    if (5 + len_r >= sig.size()) return false;
    const size_t len_s = sig[5 + len_r];
    if (len_r + len_s + 6 != sig.size()) return false; // nothing after S

    if (sig[2] != 0x02) return false;
    if (len_r == 0) return false;
    if (sig[4] & 0x80) return false;
    if (len_r > 1 && sig[4] == 0x00 && !(sig[5] & 0x80)) return false;

    if (sig[len_r + 4] != 0x02) return false;
    if (len_s == 0) return false;
    if (sig[len_r + 6] & 0x80) return false;
    if (len_s > 1 && sig[len_r + 6] == 0x00 && !(sig[len_r + 7] & 0x80)) return false;
    return true;
}

} // namespace

bool IsAuthWellFormed(const OpAuth& auth)
{
    switch (auth.alg) {
    case KEY_ALG_SECP256K1:
        if (auth.key.size() != CPubKey::COMPRESSED_SIZE || (auth.key[0] != 0x02 && auth.key[0] != 0x03)) return false;
        return IsStrictDer(auth.sig) && CPubKey::CheckLowS(auth.sig);
    default:
        return false;
    }
}

bool VerifyAuth(const OpAuth& auth, const Hash256& hash)
{
    if (!IsAuthWellFormed(auth)) return false;
    switch (auth.alg) {
    case KEY_ALG_SECP256K1:
        return CPubKey(auth.key.begin(), auth.key.end()).Verify(uint256{std::span<const unsigned char>{hash.data(), hash.size()}}, auth.sig);
    default:
        return false;
    }
}

} // namespace o_layer2
