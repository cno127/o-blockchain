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
#include <set>
#include <tuple>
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
int g_journal_stores GUARDED_BY(g_journal_mutex){0}; //!< see OJournalStoresForTesting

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

using JournalKey = std::tuple<uint8_t, std::string, uint256>;
//! The records the open journal has an entry for.
std::set<JournalKey> g_journal_known GUARDED_BY(g_journal_mutex);
//! Between OJournalNoteAhead and OJournalStoreNoted: entries are added without storing the journal.
bool g_journal_noting GUARDED_BY(g_journal_mutex){false};
//! The journal in memory has entries the stored one has not.
bool g_journal_unsaved GUARDED_BY(g_journal_mutex){false};
//! See OJournalNoteAheadForTesting.
bool g_note_ahead_enabled GUARDED_BY(g_journal_mutex){true};

bool Known(uint8_t kind, const std::string& user_key, const uint256& id) EXCLUSIVE_LOCKS_REQUIRED(g_journal_mutex)
{
    return g_journal_known.count(JournalKey{kind, user_key, id}) > 0;
}

//! Store the journal as it stands.
void Store() EXCLUSIVE_LOCKS_REQUIRED(g_journal_mutex)
{
    MaybeFailStoreForTesting();
    ++g_journal_stores;
    if (!g_brightid_db->WriteBlockJournal(g_journal_block, ToBytes(g_journal_entries))) {
        throw std::runtime_error("failed to store the journal of block " + g_journal_block.GetHex());
    }
    g_journal_unsaved = false;
}

//! Add the entry. Its record is written by the caller right after this, and
//! without a stored entry it could never be put back: so the journal is
//! stored here, BEFORE the record, unless the entries are being noted ahead
//! of every write (then OJournalStoreNoted stores them, once).
void Append(OUndoEntry&& entry) EXCLUSIVE_LOCKS_REQUIRED(g_journal_mutex)
{
    g_journal_known.insert(JournalKey{entry.kind, entry.user_key, entry.id});
    g_journal_entries.push_back(std::move(entry));
    if (g_journal_noting) {
        g_journal_unsaved = true;
        return;
    }
    Store();
}

//! With apply = false nothing is written: the answer is whether the entry CAN be put back.
template <typename Record, typename WriteFn, typename EraseFn>
bool Restore(const OUndoEntry& entry, bool apply, WriteFn write, EraseFn erase)
{
    if (!entry.had_previous) return apply ? erase() : true;
    Record record;
    if (!FromBytes(entry.previous, record)) return false;
    return apply ? write(record) : true;
}

//! Put one record back (apply = true), or only check that it can be (apply = false).
bool UndoEntry(const OUndoEntry& entry, bool apply)
{
    switch (entry.kind) {
    case UNDO_USER: {
        // The link is stored in both directions: remove the one the block
        // wrote before putting the earlier one back.
        if (apply) g_brightid_db->UnlinkAddresses(entry.user_key);
        const bool ok = Restore<VerifiedUser>(
            entry, apply,
            [&](const VerifiedUser& user) { return g_brightid_db->WriteUser(entry.user_key, user); },
            [&] { return g_brightid_db->EraseUser(entry.user_key); });
        if (ok && entry.had_link && apply) return g_brightid_db->LinkAddresses(entry.user_key, entry.previous_link);
        return ok;
    }
    case UNDO_WATER_PRICE:
        if (!OMeasurement::g_measurement_db) return false;
        return Restore<OMeasurement::WaterPriceMeasurement>(
            entry, apply,
            [&](const OMeasurement::WaterPriceMeasurement& m) { return OMeasurement::g_measurement_db->WriteWaterPrice(entry.id, m); },
            [&] { return OMeasurement::g_measurement_db->EraseWaterPrice(entry.id); });
    case UNDO_EXCHANGE_RATE:
        if (!OMeasurement::g_measurement_db) return false;
        return Restore<OMeasurement::ExchangeRateMeasurement>(
            entry, apply,
            [&](const OMeasurement::ExchangeRateMeasurement& m) { return OMeasurement::g_measurement_db->WriteExchangeRate(entry.id, m); },
            [&] { return OMeasurement::g_measurement_db->EraseExchangeRate(entry.id); });
    case UNDO_INVITE:
        if (!OMeasurement::g_measurement_db) return false;
        return Restore<OMeasurement::MeasurementInvite>(
            entry, apply,
            [&](const OMeasurement::MeasurementInvite& invite) { return OMeasurement::g_measurement_db->WriteInvite(entry.id, invite); },
            [&] { return OMeasurement::g_measurement_db->EraseInvite(entry.id); });
    case UNDO_CURRENCY_STATUS:
        return Restore<CurrencyStabilityInfo>(
            entry, apply,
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
    g_journal_known.clear();
    g_journal_noting = false;
    g_journal_unsaved = false;
    if (!g_brightid_db) return;
    if (g_brightid_db->HasBlockJournal(block_hash)) {
        // The block is connected a second time: the values noted the first time are kept.
        const auto stored{g_brightid_db->ReadBlockJournal(block_hash)};
        if (!stored.has_value() || !FromBytes(*stored, g_journal_entries)) {
            // There, and it cannot be read. Going on would replace it with a
            // new one and lose what the block changed the first time.
            g_journal_entries.clear();
            g_journal_open = false;
            throw std::runtime_error("the journal of block " + block_hash.GetHex() + " is stored and cannot be read");
        }
        for (const auto& e : g_journal_entries) g_journal_known.insert(JournalKey{e.kind, e.user_key, e.id});
        return;
    }
    // Every applied block has a journal, even an empty one: see OBlockStateApplied.
    Store();
}

bool OBlockStateApplied(const uint256& block_hash)
{
    LOCK(g_journal_mutex);
    return g_brightid_db && g_brightid_db->HasBlockJournal(block_hash);
}

void OJournalEnd()
{
    LOCK(g_journal_mutex);
    g_journal_open = false;
    g_journal_noting = false;
    g_journal_unsaved = false;
    g_journal_entries.clear();
    g_journal_known.clear();
}

void OJournalNoteAhead()
{
    LOCK(g_journal_mutex);
    if (g_journal_open && g_note_ahead_enabled) g_journal_noting = true;
}

void OJournalStoreNoted()
{
    LOCK(g_journal_mutex);
    g_journal_noting = false;
    if (g_journal_open && g_journal_unsaved && g_brightid_db) Store();
}

void OJournalNoteAheadForTesting(bool enabled)
{
    LOCK(g_journal_mutex);
    g_note_ahead_enabled = enabled;
}

void OJournalFailStoreForTesting(int nth)
{
    LOCK(g_journal_mutex);
    g_fail_store_countdown = nth;
}

int OJournalStoresForTesting()
{
    LOCK(g_journal_mutex);
    return g_journal_stores;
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
    const uint256 block_hash{pindex->GetBlockHash()};
    try {
        // History of the block's stabilization payments: kept here, once, for a
        // block that joined the chain, from the state the block was checked against
        // (before its own measurements change it) and dated with the block's time.
        g_stabilization_mining.RecordBlockStabilization(block_hash, block, pindex->nHeight, pindex->GetBlockTime());
        OJournalBegin(block_hash);
        // Before anything is written: note the value every record named by
        // the block's messages has now, and store the journal once. (It was
        // written whole again, and the disk made to confirm it, before every
        // record.) A message that ends up refused leaves an entry that puts
        // back what is already there. A record that was not noted here is
        // noted, and the journal stored, right before it is written.
        OJournalNoteAhead();
        NoteOBlockRecords(block);
        NoteSilentSeats(pindex->GetBlockTime());
        const int64_t previous_block_time{pindex->pprev ? pindex->pprev->GetBlockTime() : 0};
        NotePaidMeasurements(previous_block_time);
        OJournalStoreNoted();
        // The measurements the block pays, from the state it was checked
        // against: before anything else of the block is written.
        MarkMeasurementsPaid(previous_block_time);
        // The seats of the validators who did not answer in their time, before the block's own answers are read.
        ReleaseSilentSeats(pindex->GetBlockTime());
        // A transaction the O rules do not accept is skipped: that is not a failure.
        ProcessOTransactions(block, pindex);
        // Issue #5: the stability state changes here and nowhere else. It is
        // recomputed from the measurements stored once this block's own are in,
        // over the window that ends at the block's time, so that every node, and
        // the same node replaying the block later, computes it from the same data.
        OMeasurement::g_measurement_system.RecalculateCurrencyStabilityAt(pindex->nHeight, pindex->GetBlockTime());
        OJournalEnd();
        // What the node reports follows the chain (measurement_system.h, ReportTime).
        OMeasurement::SetChainTimeForReports(pindex->GetBlockTime());
        return true;
    } catch (const std::exception& e) {
        // A database that cannot write throws. Whatever this block already
        // wrote is in its journal: put it back, so that the databases are
        // those of the block before, and tell the caller.
        LogError("O Block Undo: the O state of block %s could not be stored (%s); putting back what was written\n", block_hash.GetHex(), e.what());
        OJournalEnd();
        if (!UndoOBlockState(block_hash)) {
            LogError("O Block Undo: what block %s wrote could not be put back; its journal is kept\n", block_hash.GetHex());
        }
        return false;
    }
}

bool UndoOBlockState(const uint256& block_hash)
{
    LOCK(g_journal_mutex);
    std::vector<OUndoEntry> entries;
    if (g_brightid_db) {
        const auto stored{g_brightid_db->ReadBlockJournal(block_hash)};
        if (!stored.has_value() && g_brightid_db->HasBlockJournal(block_hash)) {
            // There, and the database cannot give it back: that is not "no journal".
            LogError("O Block Undo: the journal of block %s is stored and cannot be read; nothing was changed\n", block_hash.GetHex());
            return false;
        }
        if (stored.has_value()) {
            // First pass, nothing written: can every record be put back? An
            // undo that stops half way leaves a state that never existed.
            bool possible{FromBytes(*stored, entries)};
            for (auto it = entries.begin(); possible && it != entries.end(); ++it) {
                possible = UndoEntry(*it, /*apply=*/false);
            }
            if (!possible) {
                LogError("O Block Undo: the journal of block %s cannot be replayed; nothing was changed\n", block_hash.GetHex());
                return false;
            }
        }
    }
    g_stabilization_mining.ForgetBlockStabilization(block_hash);
    if (!g_brightid_db) return true;
    if (!g_brightid_db->ReadBlockJournal(block_hash).has_value()) return true;
    bool ok{true};
    try {
        for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
            if (!UndoEntry(*it, /*apply=*/true)) ok = false;
        }
        // Keep the journal if something could not be put back: the undo can be run again.
        if (ok) ok = g_brightid_db->EraseBlockJournal(block_hash);
    } catch (const std::exception& e) {
        // The database could not write. The journal is kept.
        LogError("O Block Undo: block %s: %s\n", block_hash.GetHex(), e.what());
        ok = false;
    }
    LogPrintf("O Block Undo: block %s, %d journal entries, %s\n", block_hash.GetHex(), static_cast<int>(entries.size()), ok ? "undone" : "NOT fully undone");
    return ok;
}

} // namespace OConsensus
