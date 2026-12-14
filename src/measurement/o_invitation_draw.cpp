// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <measurement/o_invitation_draw.h>

#include <consensus/brightid_integration.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_tx_validation.h>
#include <hash.h>
#include <random.h>
#include <util/strencodings.h>

#include <algorithm>
#include <utility>

namespace OMeasurement {

namespace {
bool KeyBefore(const CPubKey& a, const CPubKey& b)
{
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end());
}

//! Sorted by key bytes, each key once.
void Canonical(std::vector<CPubKey>& keys)
{
    std::sort(keys.begin(), keys.end(), KeyBefore);
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
}
} // namespace

std::vector<CPubKey> EligibleMeasurers(const OConsensus::CIdentityUserDB& db, const std::string& o_currency, int64_t block_time)
{
    std::vector<CPubKey> pool;
    if (o_currency.empty()) return pool;
    const auto rows{db.UserRows()};
    for (const auto& row : *rows) {
        const VerifiedUser& user{row.user};
        // The birth currency is kept with the country, as "COUNTRY:CURRENCY".
        const size_t colon{user.context_id.find(':')};
        if (colon == std::string::npos || user.context_id.compare(colon + 1, std::string::npos, o_currency) != 0) continue;
        if (!user.IsVerified() || !user.is_active) continue;
        // Judged at the time of the block, the same on every node.
        if (!OConsensus::VerificationRunsAt(user, block_time)) continue;
        const auto& linked{row.o_address};
        if (!linked) continue;
        const std::vector<unsigned char> bytes{ParseHex(*linked)};
        if (bytes.size() != CPubKey::COMPRESSED_SIZE && bytes.size() != CPubKey::SIZE) continue;
        const CPubKey key{bytes.begin(), bytes.end()};
        if (!key.IsValid()) continue;
        pool.push_back(key);
    }
    Canonical(pool);
    return pool;
}

std::map<std::string, std::vector<CPubKey>> EligibleMeasurersByCurrency(const OConsensus::CIdentityUserDB& db, int64_t block_time)
{
    std::map<std::string, std::vector<CPubKey>> pools;
    const auto rows{db.UserRows()};
    for (const auto& row : *rows) {
        const VerifiedUser& user{row.user};
        // The same conditions as EligibleMeasurers, the currency read instead of compared.
        const size_t colon{user.context_id.find(':')};
        if (colon == std::string::npos || colon + 1 >= user.context_id.size()) continue;
        if (!user.IsVerified() || !user.is_active) continue;
        if (!OConsensus::VerificationRunsAt(user, block_time)) continue;
        const auto& linked{row.o_address};
        if (!linked) continue;
        const std::vector<unsigned char> bytes{ParseHex(*linked)};
        if (bytes.size() != CPubKey::COMPRESSED_SIZE && bytes.size() != CPubKey::SIZE) continue;
        const CPubKey key{bytes.begin(), bytes.end()};
        if (!key.IsValid()) continue;
        pools[user.context_id.substr(colon + 1)].push_back(key);
    }
    for (auto& [currency, pool] : pools) Canonical(pool);
    return pools;
}

uint256 InvitationDrawSeed(const uint256& previous_block_hash, const std::string& o_currency, MeasurementType type, int height)
{
    HashWriter hasher{};
    hasher << std::string{"O/measurement-invitation-draw/1"} << previous_block_hash << o_currency << static_cast<uint8_t>(type) << height;
    return hasher.GetSHA256();
}

std::vector<CPubKey> DrawMeasurers(const std::vector<CPubKey>& pool, int count, const uint256& seed)
{
    if (count <= 0 || pool.empty()) return {};
    std::vector<CPubKey> keys{pool};
    Canonical(keys);
    const size_t wanted{std::min(static_cast<size_t>(count), keys.size())};
    // The first `wanted` places of a shuffle, drawn one by one: place i takes
    // one of the keys not yet placed, each with the same chance.
    FastRandomContext rng{seed};
    for (size_t i = 0; i < wanted; ++i) {
        const size_t j{i + static_cast<size_t>(rng.randrange(keys.size() - i))};
        std::swap(keys[i], keys[j]);
    }
    keys.resize(wanted);
    return keys;
}

} // namespace OMeasurement
