// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <consensus/o_block_undo.h>

#include <chain.h>
#include <consensus/brightid_integration.h>
#include <consensus/o_brightid_db.h>
#include <consensus/o_tx_validation.h>
#include <consensus/stabilization_mining.h>
#include <logging.h>
#include <measurement/measurement_system.h>
#include <measurement/o_measurement_db.h>
#include <primitives/block.h>
#include <serialize.h>
#include <streams.h>
#include <sync.h>

#include <cstring>
#include <exception>
#include <span>
#include <stdexcept>
#include <vector>

namespace OConsensus {

namespace {

enum : uint8_t {
    UNDO_USER = 1,
    UNDO_WATER_PRICE = 2,
    UNDO_EXCHANGE_RATE = 3,
    UNDO_INVITE = 4,
    UNDO_CURRENCY_STATUS = 5, //!< issue #5; the currency code is kept in user_key
};

struct OUndoEntry {
    uint8_t kind{0};
    std::string user_key;                //!< UNDO_USER: key of the user record
    uint256 id;                          //!< other kinds: id of the record
    bool had_previous{false};            //!< the record existed before the block
    std::vector<unsigned char> previous; //!< its serialized value then
    bool had_link{false};                //!< UNDO_USER: the user had a linked O address
    std::string previous_link;           //!< that address

    SERIALIZE_METHODS(OUndoEntry, obj)
    {
        READWRITE(obj.kind, obj.user_key, obj.id, obj.had_previous, obj.previous, obj.had_link, obj.previous_link);
    }
};

Mutex g_journal_mutex;
bool g_journal_open GUARDED_BY(g_journal_mutex){false};
uint256 g_journal_block GUARDED_BY(g_journal_mutex);
std::vector<OUndoEntry> g_journal_entries GUARDED_BY(g_journal_mutex);
int g_fail_store_countdown GUARDED_BY(g_journal_mutex){0};

//! See OJournalFailStoreForTesting.
void MaybeFailStoreForTesting() EXCLUSIVE_LOCKS_REQUIRED(g_journal_mutex)
{
    if (g_fail_store_countdown > 0 && --g_fail_store_countdown == 0) {
        throw std::runtime_error("simulated failure to write the journal of an O block");
    }
}

template <typename T>
std::vector<unsigned char> ToBytes(const T& obj)
{
    DataStream ss{};
    ss << obj;
    std::vector<unsigned char> out(ss.size());
    if (!out.empty()) std::memcpy(out.data(), ss.data(), ss.size());
    return out;
}

template <typename T>
bool FromBytes(const std::vector<unsigned char>& bytes, T& obj)
{
    try {
        DataStream ss{std::span<const unsigned char>{bytes}};
        ss >> obj;
        return true;
    } catch (const std::exception& e) {
        LogPrintf("O Block Undo: cannot read a journal value: %s\n", e.what());
        return false;
    }
}

bool Known(uint8_t kind, const std::string& user_key, const uint256& id) EXCLUSIVE_LOCKS_REQUIRED(g_journal_mutex)
{
    for (const auto& e : g_journal_entries) {
        if (e.kind == kind && e.user_key == user_key && e.id == id) return true;
    }
    return false;
}

//! Add the entry and store the journal, BEFORE the record itself is written.
void Append(OUndoEntry&& entry) EXCLUSIVE_LOCKS_REQUIRED(g_journal_mutex)
{
    g_journal_entries.push_back(std::move(entry));
    MaybeFailStoreForTesting();
    if (!g_brightid_db->WriteBlockJournal(g_journal_block, ToBytes(g_journal_entries))) {
        LogPrintf("O Block Undo: failed to store the journal of block %s\n", g_journal_block.GetHex());
    }
}

template <typename Record, typename WriteFn, typename EraseFn>
bool Restore(const OUndoEntry& entry, WriteFn write, EraseFn erase)
{
    if (!entry.had_previous) return erase();
    Record record;
    if (!FromBytes(entry.previous, record)) return false;
    return write(record);
}

bool UndoEntry(const OUndoEntry& entry)
{
    switch (entry.kind) {
    case UNDO_USER: {
        // The link is stored in both directions: remove the one the block
        // wrote before putting the earlier one back.
        g_brightid_db->UnlinkAddresses(entry.user_key);
        const bool ok = Restore<VerifiedUser>(
            entry,
            [&](const VerifiedUser& user) { return g_brightid_db->WriteUser(entry.user_key, user); },
            [&] { return g_brightid_db->EraseUser(entry.user_key); });
        if (ok && entry.had_link) return g_brightid_db->LinkAddresses(entry.user_key, entry.previous_link);
        return ok;
    }
    case UNDO_WATER_PRICE:
        if (!OMeasurement::g_measurement_db) return false;
        return Restore<OMeasurement::WaterPriceMeasurement>(
            entry,
            [&](const OMeasurement::WaterPriceMeasurement& m) { return OMeasurement::g_measurement_db->WriteWaterPrice(entry.id, m); },
            [&] { return OMeasurement::g_measurement_db->EraseWaterPrice(entry.id); });
    case UNDO_EXCHANGE_RATE:
        if (!OMeasurement::g_measurement_db) return false;
        return Restore<OMeasurement::ExchangeRateMeasurement>(
            entry,
            [&](const OMeasurement::ExchangeRateMeasurement& m) { return OMeasurement::g_measurement_db->WriteExchangeRate(entry.id, m); },
            [&] { return OMeasurement::g_measurement_db->EraseExchangeRate(entry.id); });
    case UNDO_INVITE:
        if (!OMeasurement::g_measurement_db) return false;
        return Restore<OMeasurement::MeasurementInvite>(
            entry,
            [&](const OMeasurement::MeasurementInvite& invite) { return OMeasurement::g_measurement_db->WriteInvite(entry.id, invite); },
            [&] { return OMeasurement::g_measurement_db->EraseInvite(entry.id); });
    case UNDO_CURRENCY_STATUS:
        return Restore<CurrencyStabilityInfo>(
            entry,
            [&](const CurrencyStabilityInfo& info) { return g_stabilization_mining.RestoreStabilityStatus(entry.user_key, info); },
            [&] { return g_stabilization_mining.RestoreStabilityStatus(entry.user_key, std::nullopt); });
    default:
        LogPrintf("O Block Undo: unknown journal entry kind %d\n", static_cast<int>(entry.kind));
        return false;
    }
}

} // namespace

void OJournalBegin(const uint256& block_hash)
{
    LOCK(g_journal_mutex);
    g_journal_open = true;
    g_journal_block = block_hash;
    g_journal_entries.clear();
    if (!g_brightid_db) return;
    const auto stored{g_brightid_db->ReadBlockJournal(block_hash)};
    if (stored.has_value() && !FromBytes(*stored, g_journal_entries)) g_journal_entries.clear();
    if (!stored.has_value()) MaybeFailStoreForTesting();
    // Every applied block has a journal, even an empty one: see OBlockStateApplied.
    if (!stored.has_value() && !g_brightid_db->WriteBlockJournal(block_hash, ToBytes(g_journal_entries))) {
        LogPrintf("O Block Undo: failed to store the journal of block %s\n", block_hash.GetHex());
    }
}

bool OBlockStateApplied(const uint256& block_hash)
{
    LOCK(g_journal_mutex);
    return g_brightid_db && g_brightid_db->ReadBlockJournal(block_hash).has_value();
}

void OJournalEnd()
{
    LOCK(g_journal_mutex);
    g_journal_open = false;
    g_journal_entries.clear();
}

void OJournalFailStoreForTesting(int nth)
{
    LOCK(g_journal_mutex);
    g_fail_store_countdown = nth;
}

void OJournalUser(const std::string& user_key)
{
    LOCK(g_journal_mutex);
    if (!g_journal_open || !g_brightid_db || Known(UNDO_USER, user_key, uint256{})) return;
    OUndoEntry entry;
    entry.kind = UNDO_USER;
    entry.user_key = user_key;
    if (const auto user{g_brightid_db->ReadUser(user_key)}) {
        entry.had_previous = true;
        entry.previous = ToBytes(*user);
    }
    if (const auto link{g_brightid_db->GetOAddress(user_key)}) {
        entry.had_link = true;
        entry.previous_link = *link;
    }
    Append(std::move(entry));
}

void OJournalWaterPrice(const uint256& measurement_id)
{
    LOCK(g_journal_mutex);
    if (!g_journal_open || !g_brightid_db || !OMeasurement::g_measurement_db || Known(UNDO_WATER_PRICE, {}, measurement_id)) return;
    OUndoEntry entry;
    entry.kind = UNDO_WATER_PRICE;
    entry.id = measurement_id;
    if (const auto record{OMeasurement::g_measurement_db->ReadWaterPrice(measurement_id)}) {
        entry.had_previous = true;
        entry.previous = ToBytes(*record);
    }
    Append(std::move(entry));
}

void OJournalExchangeRate(const uint256& measurement_id)
{
    LOCK(g_journal_mutex);
    if (!g_journal_open || !g_brightid_db || !OMeasurement::g_measurement_db || Known(UNDO_EXCHANGE_RATE, {}, measurement_id)) return;
    OUndoEntry entry;
    entry.kind = UNDO_EXCHANGE_RATE;
    entry.id = measurement_id;
    if (const auto record{OMeasurement::g_measurement_db->ReadExchangeRate(measurement_id)}) {
        entry.had_previous = true;
        entry.previous = ToBytes(*record);
    }
    Append(std::move(entry));
}

void OJournalInvite(const uint256& invite_id)
{
    LOCK(g_journal_mutex);
    if (!g_journal_open || !g_brightid_db || !OMeasurement::g_measurement_db || Known(UNDO_INVITE, {}, invite_id)) return;
    OUndoEntry entry;
    entry.kind = UNDO_INVITE;
    entry.id = invite_id;
    if (const auto record{OMeasurement::g_measurement_db->ReadInvite(invite_id)}) {
        entry.had_previous = true;
        entry.previous = ToBytes(*record);
    }
    Append(std::move(entry));
}

void OJournalCurrencyStatus(const std::string& currency)
{
    LOCK(g_journal_mutex);
    if (!g_journal_open || !g_brightid_db || Known(UNDO_CURRENCY_STATUS, currency, uint256{})) return;
    OUndoEntry entry;
    entry.kind = UNDO_CURRENCY_STATUS;
    entry.user_key = currency;
    if (const auto info{g_stabilization_mining.GetStabilityStatus(currency)}) {
        entry.had_previous = true;
        entry.previous = ToBytes(*info);
    }
    Append(std::move(entry));
}

bool ApplyOBlockState(const CBlock& block, const CBlockIndex* pindex)
{
    if (!pindex) return false;
    // History of the block's stabilization payments: kept here, once, for a
    // block that joined the chain, from the state the block was checked against
    // (before its own measurements change it) and dated with the block's time.
    g_stabilization_mining.RecordBlockStabilization(pindex->GetBlockHash(), block, pindex->nHeight, pindex->GetBlockTime());
    OJournalBegin(pindex->GetBlockHash());
    const bool processed{ProcessOTransactions(block, pindex)};
    // Issue #5: the stability state changes here and nowhere else. It is
    // recomputed from the measurements stored once this block's own are in,
    // over the window that ends at the block's time, so that every node, and
    // the same node replaying the block later, computes it from the same data.
    OMeasurement::g_measurement_system.RecalculateCurrencyStabilityAt(pindex->nHeight, pindex->GetBlockTime());
    OJournalEnd();
    return processed;
}

bool UndoOBlockState(const uint256& block_hash)
{
    LOCK(g_journal_mutex);
    g_stabilization_mining.ForgetBlockStabilization(block_hash);
    if (!g_brightid_db) return true;
    const auto stored{g_brightid_db->ReadBlockJournal(block_hash)};
    if (!stored.has_value()) return true;
    std::vector<OUndoEntry> entries;
    if (!FromBytes(*stored, entries)) return false;
    bool ok{true};
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        if (!UndoEntry(*it)) ok = false;
    }
    // Keep the journal if something could not be put back: the undo can be run again.
    if (ok) ok = g_brightid_db->EraseBlockJournal(block_hash);
    LogPrintf("O Block Undo: block %s, %d journal entries, %s\n", block_hash.GetHex(), static_cast<int>(entries.size()), ok ? "undone" : "NOT fully undone");
    return ok;
}

} // namespace OConsensus
