// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_O_DB_STATE_HASH_H
#define BITCOIN_CONSENSUS_O_DB_STATE_HASH_H

#include <dbwrapper.h>
#include <hash.h>
#include <uint256.h>

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace OConsensus {

//! Reads a whole key or value of a database as raw bytes.
struct ORawDbBytes {
    std::vector<std::byte> bytes;
    template <typename Stream>
    void Unserialize(Stream& s)
    {
        bytes.resize(s.size());
        if (!bytes.empty()) s.read(std::span<std::byte>{bytes});
    }
};

//! Hash of every key and value of a database, in key order. Two databases with
//! the same records give the same hash. Used by tests to show that a block
//! that was refused, or connected then removed, left nothing behind.
inline uint256 ODbStateHash(CDBWrapper& db)
{
    HashWriter hasher{};
    std::unique_ptr<CDBIterator> it(db.NewIterator());
    for (it->SeekToFirst(); it->Valid(); it->Next()) {
        ORawDbBytes key, value;
        if (!it->GetKey(key) || !it->GetValue(value)) continue;
        hasher << static_cast<uint64_t>(key.bytes.size());
        hasher.write(std::span<const std::byte>{key.bytes});
        hasher << static_cast<uint64_t>(value.bytes.size());
        hasher.write(std::span<const std::byte>{value.bytes});
    }
    return hasher.GetSHA256();
}

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_O_DB_STATE_HASH_H
