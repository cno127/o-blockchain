// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <measurement/o_measurement_db.h>

#include <algorithm>
#include <serialize.h>
#include <string>
#include <utility>
#include <vector>

#include <consensus/o_db_state_hash.h>
#include <common/args.h>
#include <logging.h>
#include <util/fs.h>
#include <util/time.h>
#include <streams.h>

namespace OMeasurement {

// Global instance (initialized in init.cpp)
std::unique_ptr<CMeasurementDB> g_measurement_db;

namespace {

/** Key of the range index. Its bytes sort by prefix, then lane (a currency, or
 *  "from/to" for an exchange rate), then time, then record id: the records of
 *  one lane in a window of time are next to each other. */
struct RangeKey {
    uint8_t prefix{0};
    std::string lane;
    uint64_t time{0}; //!< TimeKey() of the record's timestamp
    uint256 id;

    template <typename Stream>
    void Serialize(Stream& s) const
    {
        s << prefix << lane;
        ser_writedata32be(s, static_cast<uint32_t>(time >> 32));
        ser_writedata32be(s, static_cast<uint32_t>(time & 0xffffffffULL));
        s << id;
    }
    template <typename Stream>
    void Unserialize(Stream& s)
    {
        s >> prefix >> lane;
        const uint64_t high{ser_readdata32be(s)};
        const uint64_t low{ser_readdata32be(s)};
        time = (high << 32) | low;
        s >> id;
    }
};

//! A timestamp as an unsigned number in the same order (the sign bit flipped),
//! written most significant byte first so that byte order is time order.
uint64_t TimeKey(int64_t timestamp) { return static_cast<uint64_t>(timestamp) ^ (uint64_t{1} << 63); }

RangeKey WaterKey(const WaterPriceMeasurement& m, const uint256& id)
{
    return RangeKey{DB_WATER_BY_CURRENCY, m.currency_code, TimeKey(m.timestamp), id};
}

RangeKey RateKey(const ExchangeRateMeasurement& m, const uint256& id)
{
    return RangeKey{DB_EXCHANGE_BY_PAIR, m.from_currency + "/" + m.to_currency, TimeKey(m.timestamp), id};
}

//! One key per invitation to validate a measurement: its seats.
using SeatKey = std::pair<uint8_t, std::pair<uint256, uint256>>;
SeatKey SeatKeyOf(const uint256& measurement_id, const uint256& invite_id) { return {DB_VALIDATION_SEAT, {measurement_id, invite_id}}; }

//! One key per measurement while it waits for validators, in the order of the dates. The value says which table it is in.
RangeKey WaitingKey(int64_t timestamp, const uint256& id) { return RangeKey{DB_AWAITING_VALIDATORS, "", TimeKey(timestamp), id}; }
constexpr uint8_t WAITING_WATER{0};
constexpr uint8_t WAITING_RATE{1};

//! One key per measurement owed its payment, in the order of the dates. The value says which table it is in.
RangeKey DueKey(int64_t timestamp, const uint256& id) { return RangeKey{DB_PAYMENT_DUE, "", TimeKey(timestamp), id}; }

//! A measurement is owed its payment when an invited person made it (it names
//! its invitation), two of its invited validators said yes, and it was not paid.
template <typename Measurement>
bool PaymentIsDue(const Measurement& m)
{
    return !m.invite_id.IsNull() && !m.is_paid && ValidationAccepts(m.validators.size(), m.validators_against.size());
}

//! The invitations to validate a measurement, `except` left out.
std::vector<uint256> SeatsOf(CDBWrapper& db, const uint256& measurement_id, const uint256* except = nullptr)
{
    std::vector<uint256> seats;
    std::unique_ptr<CDBIterator> iterator(db.NewIterator());
    for (iterator->Seek(SeatKeyOf(measurement_id, uint256{})); iterator->Valid(); iterator->Next()) {
        SeatKey key;
        if (!iterator->GetKey(key) || key.first != DB_VALIDATION_SEAT || key.second.first != measurement_id) break;
        if (except && key.second.second == *except) continue;
        seats.push_back(key.second.second);
    }
    return seats;
}

//! One key per seat that is held and not answered, in the order of the end of its time.
RangeKey SeatEndKey(const MeasurementInvite& invite, const uint256& id) { return RangeKey{DB_SEAT_BY_END, "", TimeKey(invite.expires_at), id}; }
bool SeatEnds(const MeasurementInvite& invite)
{
    return IsValidationInviteType(invite.type) && !invite.measurement_id.IsNull() && !invite.is_used && !invite.is_expired;
}

//! The seats of a measurement: how many it was ever given, how many are held.
struct SeatCount {
    size_t given{0};
    size_t held{0};
};
SeatCount CountSeats(CDBWrapper& db, const uint256& measurement_id, const uint256* except = nullptr)
{
    SeatCount count;
    for (const uint256& seat : SeatsOf(db, measurement_id, except)) {
        ++count.given;
        MeasurementInvite invite;
        if (!db.Read(std::make_pair(DB_INVITE, seat), invite) || invite.HoldsSeat()) ++count.held;
    }
    return count;
}

//! A measurement waits for validators when an invited person made it (it names
//! its invitation) and it holds fewer seats than its answers so far call for:
//! two, three when the two disagree, none once it is decided. A seat given up
//! (not answered in its time) is not held. It waits no more once it was given
//! as many seats as one measurement may have.
template <typename Measurement>
bool Waits(const Measurement& m, const SeatCount& seats)
{
    return !m.invite_id.IsNull() && seats.given < static_cast<size_t>(VALIDATION_INVITATIONS_MAX_PER_MEASUREMENT) &&
           seats.held < static_cast<size_t>(ValidationSeatsNeeded(m.validators.size(), m.validators_against.size()));
}

//! After a seat of a measurement was taken or freed: does it wait?
void RefreshWaiting(CDBWrapper& db, CDBBatch& batch, const MeasurementInvite& seat, const SeatCount& seats)
{
    if (seat.type == MeasurementType::ONLINE_EXCHANGE_VALIDATION) {
        ExchangeRateMeasurement m;
        if (!db.Read(std::make_pair(DB_EXCHANGE_RATE, seat.measurement_id), m)) return;
        if (Waits(m, seats)) {
            batch.Write(WaitingKey(m.timestamp, seat.measurement_id), WAITING_RATE);
        } else {
            batch.Erase(WaitingKey(m.timestamp, seat.measurement_id));
        }
    } else {
        WaterPriceMeasurement m;
        if (!db.Read(std::make_pair(DB_WATER_PRICE, seat.measurement_id), m)) return;
        if (Waits(m, seats)) {
            batch.Write(WaitingKey(m.timestamp, seat.measurement_id), WAITING_WATER);
        } else {
            batch.Erase(WaitingKey(m.timestamp, seat.measurement_id));
        }
    }
}

//! Present once the range index covers every record.
const std::pair<uint8_t, std::string> RANGE_INDEX_MARKER{DB_MEASUREMENT_VERSION, "range_index_1"};

//! Write a record and its index key; the index key of the record it replaces goes.
void PutWater(CDBWrapper& db, CDBBatch& batch, const uint256& id, const WaterPriceMeasurement& m)
{
    WaterPriceMeasurement old;
    if (db.Read(std::make_pair(DB_WATER_PRICE, id), old)) {
        batch.Erase(WaterKey(old, id));
        batch.Erase(WaitingKey(old.timestamp, id));
        batch.Erase(DueKey(old.timestamp, id));
    }
    batch.Write(std::make_pair(DB_WATER_PRICE, id), m);
    batch.Write(WaterKey(m, id), uint8_t{1});
    if (Waits(m, CountSeats(db, id))) batch.Write(WaitingKey(m.timestamp, id), WAITING_WATER);
    if (PaymentIsDue(m)) batch.Write(DueKey(m.timestamp, id), WAITING_WATER);
}

void DropWater(CDBWrapper& db, CDBBatch& batch, const uint256& id)
{
    WaterPriceMeasurement old;
    if (db.Read(std::make_pair(DB_WATER_PRICE, id), old)) {
        batch.Erase(WaterKey(old, id));
        batch.Erase(WaitingKey(old.timestamp, id));
        batch.Erase(DueKey(old.timestamp, id));
    }
    batch.Erase(std::make_pair(DB_WATER_PRICE, id));
}

void PutRate(CDBWrapper& db, CDBBatch& batch, const uint256& id, const ExchangeRateMeasurement& m)
{
    ExchangeRateMeasurement old;
    if (db.Read(std::make_pair(DB_EXCHANGE_RATE, id), old)) {
        batch.Erase(RateKey(old, id));
        batch.Erase(WaitingKey(old.timestamp, id));
        batch.Erase(DueKey(old.timestamp, id));
    }
    batch.Write(std::make_pair(DB_EXCHANGE_RATE, id), m);
    batch.Write(RateKey(m, id), uint8_t{1});
    if (Waits(m, CountSeats(db, id))) batch.Write(WaitingKey(m.timestamp, id), WAITING_RATE);
    if (PaymentIsDue(m)) batch.Write(DueKey(m.timestamp, id), WAITING_RATE);
}

void DropRate(CDBWrapper& db, CDBBatch& batch, const uint256& id)
{
    ExchangeRateMeasurement old;
    if (db.Read(std::make_pair(DB_EXCHANGE_RATE, id), old)) {
        batch.Erase(RateKey(old, id));
        batch.Erase(WaitingKey(old.timestamp, id));
        batch.Erase(DueKey(old.timestamp, id));
    }
    batch.Erase(std::make_pair(DB_EXCHANGE_RATE, id));
}

//! The invitations of one kind for one currency are one lane, in the order of their dates.
std::string InviteLane(MeasurementType type, const std::string& currency)
{
    return std::to_string(static_cast<int>(type)) + "/" + currency;
}

RangeKey InviteKey(const MeasurementInvite& invite, const uint256& id)
{
    return RangeKey{DB_INVITE_BY_LANE, InviteLane(invite.type, invite.currency_code), TimeKey(invite.created_at), id};
}

RangeKey OpenInviteKey(const MeasurementInvite& invite, const uint256& id)
{
    return RangeKey{DB_INVITE_OPEN_BY_LANE, InviteLane(invite.type, invite.currency_code), TimeKey(invite.created_at), id};
}

//! How many keys of one lane of an index lie in a window of time, both ends included.
size_t CountLane(CDBWrapper& db, uint8_t prefix, const std::string& lane, int64_t start_time, int64_t end_time)
{
    const uint64_t last{TimeKey(end_time)};
    size_t count{0};
    std::unique_ptr<CDBIterator> iterator(db.NewIterator());
    for (iterator->Seek(RangeKey{prefix, lane, TimeKey(start_time), uint256{}}); iterator->Valid(); iterator->Next()) {
        RangeKey key;
        if (!iterator->GetKey(key) || key.prefix != prefix || key.lane != lane || key.time > last) break;
        ++count;
    }
    return count;
}

//! Present once the index covers every invitation.
const std::pair<uint8_t, std::string> INVITE_INDEX_MARKER{DB_MEASUREMENT_VERSION, "invite_index_1"};

void PutInvite(CDBWrapper& db, CDBBatch& batch, const uint256& id, const MeasurementInvite& invite)
{
    MeasurementInvite old;
    if (db.Read(std::make_pair(DB_INVITE, id), old)) {
        batch.Erase(InviteKey(old, id));
        batch.Erase(OpenInviteKey(old, id));
        if (IsValidationInviteType(old.type)) batch.Erase(SeatKeyOf(old.measurement_id, id));
        if (SeatEnds(old)) batch.Erase(SeatEndKey(old, id));
    }
    batch.Write(std::make_pair(DB_INVITE, id), invite);
    batch.Write(InviteKey(invite, id), uint8_t{1});
    if (!invite.is_used) batch.Write(OpenInviteKey(invite, id), uint8_t{1});
    // An invitation to validate takes a seat of its measurement.
    if (IsValidationInviteType(invite.type) && !invite.measurement_id.IsNull()) {
        batch.Write(SeatKeyOf(invite.measurement_id, id), uint8_t{1});
        if (SeatEnds(invite)) batch.Write(SeatEndKey(invite, id), uint8_t{1});
        SeatCount seats{CountSeats(db, invite.measurement_id, &id)};
        ++seats.given;
        if (invite.HoldsSeat()) ++seats.held;
        RefreshWaiting(db, batch, invite, seats);
    }
}

void DropInvite(CDBWrapper& db, CDBBatch& batch, const uint256& id)
{
    MeasurementInvite old;
    if (db.Read(std::make_pair(DB_INVITE, id), old)) {
        batch.Erase(InviteKey(old, id));
        batch.Erase(OpenInviteKey(old, id));
        // The seat is free again: the measurement may wait once more.
        if (IsValidationInviteType(old.type) && !old.measurement_id.IsNull()) {
            batch.Erase(SeatKeyOf(old.measurement_id, id));
            if (SeatEnds(old)) batch.Erase(SeatEndKey(old, id));
            RefreshWaiting(db, batch, old, CountSeats(db, old.measurement_id, &id));
        }
    }
    batch.Erase(std::make_pair(DB_INVITE, id));
}

} // namespace

CMeasurementDB::CMeasurementDB(size_t cache_size, bool memory_only, bool wipe_data)
{
    DBParams db_params;
    db_params.path = gArgs.GetDataDirNet() / "measurements";
    db_params.cache_bytes = cache_size;
    db_params.memory_only = memory_only;
    db_params.wipe_data = wipe_data;
    db_params.obfuscate = true;  // Obfuscate for security
    
    try {
        m_db = std::make_unique<CDBWrapper>(db_params);
        EnsureRangeIndex();
        EnsureInviteIndex();
        LogPrintf("O Measurement DB: Opened database at %s (cache: %d MB, memory_only: %d)\n",
                  fs::PathToString(db_params.path), cache_size / (1024 * 1024), memory_only);
    } catch (const std::exception& e) {
        LogPrintf("O Measurement DB: Error opening database: %s\n", e.what());
        throw;
    }
}

CMeasurementDB::~CMeasurementDB() = default;

// ===== Water Price Measurement Operations =====

bool CMeasurementDB::WriteWaterPrice(const uint256& measurement_id, const WaterPriceMeasurement& measurement)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    PutWater(*m_db, batch, measurement_id, measurement);
    
    bool success = m_db->WriteBatch(batch, true);
    
    if (success) {
        LogDebug(BCLog::NET, "O Measurement DB: Wrote water price %s for %s (price: %d)\n",
                 measurement_id.ToString().substr(0, 16), measurement.currency_code, measurement.price);
    }
    
    return success;
}

std::optional<WaterPriceMeasurement> CMeasurementDB::ReadWaterPrice(const uint256& measurement_id) const
{
    LOCK(m_db_mutex);
    
    WaterPriceMeasurement measurement;
    if (m_db->Read(std::make_pair(DB_WATER_PRICE, measurement_id), measurement)) {
        return measurement;
    }
    
    return std::nullopt;
}

bool CMeasurementDB::HasWaterPrice(const uint256& measurement_id) const
{
    LOCK(m_db_mutex);
    return m_db->Exists(std::make_pair(DB_WATER_PRICE, measurement_id));
}

void CMeasurementDB::EnsureRangeIndex()
{
    LOCK(m_db_mutex);
    if (m_db->Exists(RANGE_INDEX_MARKER)) return;

    CDBBatch batch(*m_db);
    size_t indexed{0};
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (iterator->Seek(DB_WATER_PRICE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_WATER_PRICE) break;
        WaterPriceMeasurement measurement;
        if (!iterator->GetValue(measurement)) continue;
        batch.Write(WaterKey(measurement, key.second), uint8_t{1});
        ++indexed;
    }
    for (iterator->Seek(DB_EXCHANGE_RATE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_EXCHANGE_RATE) break;
        ExchangeRateMeasurement measurement;
        if (!iterator->GetValue(measurement)) continue;
        batch.Write(RateKey(measurement, key.second), uint8_t{1});
        ++indexed;
    }
    batch.Write(RANGE_INDEX_MARKER, uint8_t{1});
    if (!m_db->WriteBatch(batch, true)) {
        LogPrintf("O Measurement DB: could not write the range index\n");
        return;
    }
    if (indexed > 0) LogPrintf("O Measurement DB: built the range index for %d records\n", indexed);
}

void CMeasurementDB::DropRangeIndexForTest()
{
    LOCK(m_db_mutex);
    CDBBatch batch(*m_db);
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (const uint8_t prefix : {DB_WATER_BY_CURRENCY, DB_EXCHANGE_BY_PAIR}) {
        for (iterator->Seek(prefix); iterator->Valid(); iterator->Next()) {
            RangeKey key;
            if (!iterator->GetKey(key) || key.prefix != prefix) break;
            batch.Erase(key);
        }
    }
    batch.Erase(RANGE_INDEX_MARKER);
    m_db->WriteBatch(batch, true);
}

uint256 CMeasurementDB::GetStateHash() const
{
    LOCK(m_db_mutex);
    return OConsensus::ODbStateHash(*m_db);
}

bool CMeasurementDB::EraseWaterPrice(const uint256& measurement_id)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    DropWater(*m_db, batch, measurement_id);
    
    return m_db->WriteBatch(batch, true);
}

std::vector<WaterPriceMeasurement> CMeasurementDB::GetWaterPricesInRange(
    const std::string& currency, int64_t start_time, int64_t end_time) const
{
    LOCK(m_db_mutex);

    // Through the range index: only the records of this currency in this
    // window are read. (It used to read and decode every water price of every
    // currency, for every currency, at every block.)
    std::vector<std::pair<uint256, WaterPriceMeasurement>> found;
    const uint64_t last{TimeKey(end_time)};
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (iterator->Seek(RangeKey{DB_WATER_BY_CURRENCY, currency, TimeKey(start_time), uint256{}}); iterator->Valid(); iterator->Next()) {
        RangeKey key;
        if (!iterator->GetKey(key) || key.prefix != DB_WATER_BY_CURRENCY || key.lane != currency || key.time > last) {
            break;
        }
        WaterPriceMeasurement measurement;
        if (!m_db->Read(std::make_pair(DB_WATER_PRICE, key.id), measurement)) continue;
        ++m_range_records_read;
        if (measurement.currency_code == currency &&
            measurement.timestamp >= start_time &&
            measurement.timestamp <= end_time) {
            found.emplace_back(key.id, std::move(measurement));
        }
    }

    // In the order of the record ids, the order this query has always answered
    // in: an average is a sum of floating point numbers, its last digits depend
    // on the order.
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<WaterPriceMeasurement> measurements;
    measurements.reserve(found.size());
    for (auto& [id, measurement] : found) measurements.push_back(std::move(measurement));

    LogDebug(BCLog::NET, "O Measurement DB: Retrieved %d water prices for %s (%d-%d)\n",
             measurements.size(), currency, start_time, end_time);

    return measurements;
}

std::vector<WaterPriceMeasurement> CMeasurementDB::GetRecentWaterPrices(
    const std::string& currency, int days) const
{
    const int64_t now{ReportTime()};
    const int64_t cutoff{now - int64_t{days} * 86400};
    return GetWaterPricesInRange(currency, cutoff, now);
}

// ===== Exchange Rate Measurement Operations =====

bool CMeasurementDB::WriteExchangeRate(const uint256& measurement_id, const ExchangeRateMeasurement& measurement)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    PutRate(*m_db, batch, measurement_id, measurement);
    
    bool success = m_db->WriteBatch(batch, true);
    
    if (success) {
        LogDebug(BCLog::NET, "O Measurement DB: Wrote exchange rate %s (%s/%s: %.6f)\n",
                 measurement_id.ToString().substr(0, 16), measurement.from_currency,
                 measurement.to_currency, measurement.exchange_rate);
    }
    
    return success;
}

std::optional<ExchangeRateMeasurement> CMeasurementDB::ReadExchangeRate(const uint256& measurement_id) const
{
    LOCK(m_db_mutex);
    
    ExchangeRateMeasurement measurement;
    if (m_db->Read(std::make_pair(DB_EXCHANGE_RATE, measurement_id), measurement)) {
        return measurement;
    }
    
    return std::nullopt;
}

bool CMeasurementDB::HasExchangeRate(const uint256& measurement_id) const
{
    LOCK(m_db_mutex);
    return m_db->Exists(std::make_pair(DB_EXCHANGE_RATE, measurement_id));
}

bool CMeasurementDB::EraseExchangeRate(const uint256& measurement_id)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    DropRate(*m_db, batch, measurement_id);
    
    return m_db->WriteBatch(batch, true);
}

std::vector<ExchangeRateMeasurement> CMeasurementDB::GetExchangeRatesInRange(
    const std::string& from_currency, const std::string& to_currency,
    int64_t start_time, int64_t end_time) const
{
    LOCK(m_db_mutex);

    // Through the range index, as GetWaterPricesInRange.
    std::vector<std::pair<uint256, ExchangeRateMeasurement>> found;
    const std::string lane{from_currency + "/" + to_currency};
    const uint64_t last{TimeKey(end_time)};
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (iterator->Seek(RangeKey{DB_EXCHANGE_BY_PAIR, lane, TimeKey(start_time), uint256{}}); iterator->Valid(); iterator->Next()) {
        RangeKey key;
        if (!iterator->GetKey(key) || key.prefix != DB_EXCHANGE_BY_PAIR || key.lane != lane || key.time > last) {
            break;
        }
        ExchangeRateMeasurement measurement;
        if (!m_db->Read(std::make_pair(DB_EXCHANGE_RATE, key.id), measurement)) continue;
        ++m_range_records_read;
        if (measurement.from_currency == from_currency &&
            measurement.to_currency == to_currency &&
            measurement.timestamp >= start_time &&
            measurement.timestamp <= end_time) {
            found.emplace_back(key.id, std::move(measurement));
        }
    }

    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<ExchangeRateMeasurement> measurements;
    measurements.reserve(found.size());
    for (auto& [id, measurement] : found) measurements.push_back(std::move(measurement));

    LogDebug(BCLog::NET, "O Measurement DB: Retrieved %d exchange rates for %s/%s\n",
             measurements.size(), from_currency, to_currency);

    return measurements;
}

std::vector<ExchangeRateMeasurement> CMeasurementDB::GetRecentExchangeRates(
    const std::string& from_currency, const std::string& to_currency, int days) const
{
    const int64_t now{ReportTime()};
    const int64_t cutoff{now - int64_t{days} * 86400};
    return GetExchangeRatesInRange(from_currency, to_currency, cutoff, now);
}

// ===== Measurement Invitation Operations =====

bool CMeasurementDB::WriteInvite(const uint256& invite_id, const MeasurementInvite& invite)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    PutInvite(*m_db, batch, invite_id, invite);
    
    bool success = m_db->WriteBatch(batch, true);
    
    if (success) {
        LogDebug(BCLog::NET, "O Measurement DB: Wrote invite %s for user %s\n",
                 invite_id.ToString().substr(0, 16), 
                 HexStr(invite.invited_user).substr(0, 16));
    }
    
    return success;
}

std::optional<MeasurementInvite> CMeasurementDB::ReadInvite(const uint256& invite_id) const
{
    LOCK(m_db_mutex);
    
    MeasurementInvite invite;
    if (m_db->Read(std::make_pair(DB_INVITE, invite_id), invite)) {
        return invite;
    }
    
    return std::nullopt;
}

bool CMeasurementDB::HasInvite(const uint256& invite_id) const
{
    LOCK(m_db_mutex);
    return m_db->Exists(std::make_pair(DB_INVITE, invite_id));
}

bool CMeasurementDB::MarkInviteUsed(const uint256& invite_id)
{
    LOCK(m_db_mutex);
    
    auto invite_opt = ReadInvite(invite_id);
    if (!invite_opt.has_value()) {
        return false;
    }
    
    MeasurementInvite invite = invite_opt.value();
    
    // SECURITY CHECK: Prevent double-use
    if (invite.is_used) {
        LogPrintf("O Measurement DB: SECURITY: Attempt to reuse invite %s\n",
                  invite_id.ToString().substr(0, 16));
        return false;
    }
    
    invite.is_used = true;
    
    return WriteInvite(invite_id, invite);
}

bool CMeasurementDB::EraseInvite(const uint256& invite_id)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    DropInvite(*m_db, batch, invite_id);
    
    return m_db->WriteBatch(batch, true);
}

void CMeasurementDB::ForEachAwaitingValidators(const std::function<bool(const AwaitingValidation&)>& visit) const
{
    LOCK(m_db_mutex);
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (iterator->Seek(RangeKey{DB_AWAITING_VALIDATORS, "", 0, uint256{}}); iterator->Valid(); iterator->Next()) {
        RangeKey key;
        if (!iterator->GetKey(key) || key.prefix != DB_AWAITING_VALIDATORS) break;
        uint8_t table{WAITING_WATER};
        if (!iterator->GetValue(table)) continue;
        AwaitingValidation waiting;
        waiting.measurement_id = key.id;
        if (table == WAITING_RATE) {
            ExchangeRateMeasurement m;
            if (!m_db->Read(std::make_pair(DB_EXCHANGE_RATE, key.id), m)) continue;
            waiting.type = MeasurementType::EXCHANGE_RATE;
            waiting.measurer = m.submitter;
            waiting.o_currency = m.from_currency;
            waiting.offline = false;
            waiting.seats_needed = ValidationSeatsNeeded(m.validators.size(), m.validators_against.size());
        } else {
            WaterPriceMeasurement m;
            if (!m_db->Read(std::make_pair(DB_WATER_PRICE, key.id), m)) continue;
            waiting.type = MeasurementType::WATER_PRICE;
            waiting.measurer = m.submitter;
            waiting.o_currency = "O" + m.currency_code;
            waiting.offline = m.source == MeasurementSource::USER_OFFLINE;
            waiting.seats_needed = ValidationSeatsNeeded(m.validators.size(), m.validators_against.size());
        }
        for (const uint256& seat : SeatsOf(*m_db, key.id)) {
            MeasurementInvite invite;
            if (!m_db->Read(std::make_pair(DB_INVITE, seat), invite)) continue;
            waiting.seated.push_back(invite.invited_user);
            if (invite.HoldsSeat()) ++waiting.held;
        }
        if (!visit(waiting)) break;
    }
}

void CMeasurementDB::ForEachPaymentDue(const std::function<bool(const PaymentDue&)>& visit) const
{
    LOCK(m_db_mutex);
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (iterator->Seek(RangeKey{DB_PAYMENT_DUE, "", 0, uint256{}}); iterator->Valid(); iterator->Next()) {
        RangeKey key;
        if (!iterator->GetKey(key) || key.prefix != DB_PAYMENT_DUE) break;
        uint8_t table{WAITING_WATER};
        if (!iterator->GetValue(table)) continue;
        PaymentDue due;
        due.measurement_id = key.id;
        if (table == WAITING_RATE) {
            ExchangeRateMeasurement m;
            if (!m_db->Read(std::make_pair(DB_EXCHANGE_RATE, key.id), m)) continue;
            due.type = MeasurementType::EXCHANGE_RATE;
            due.measurer = m.submitter;
            due.o_currency = m.from_currency;
            due.offline = false;
            due.validators = m.validators;
            due.validators_against = m.validators_against;
        } else {
            WaterPriceMeasurement m;
            if (!m_db->Read(std::make_pair(DB_WATER_PRICE, key.id), m)) continue;
            due.type = MeasurementType::WATER_PRICE;
            due.measurer = m.submitter;
            due.o_currency = "O" + m.currency_code;
            due.offline = m.source == MeasurementSource::USER_OFFLINE;
            due.validators = m.validators;
            due.validators_against = m.validators_against;
        }
        if (!visit(due)) break;
    }
}

std::vector<uint256> CMeasurementDB::SilentValidationSeats(int64_t block_time) const
{
    LOCK(m_db_mutex);
    std::vector<uint256> seats;
    const uint64_t end{TimeKey(block_time)};
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (iterator->Seek(RangeKey{DB_SEAT_BY_END, "", 0, uint256{}}); iterator->Valid(); iterator->Next()) {
        RangeKey key;
        // The same edge as the answer: one that arrives at the last second of its time is read.
        if (!iterator->GetKey(key) || key.prefix != DB_SEAT_BY_END || key.time >= end) break;
        seats.push_back(key.id);
    }
    return seats;
}

std::optional<MeasurementInvite> CMeasurementDB::ReadValidationSeat(const uint256& measurement_id, const CPubKey& user) const
{
    LOCK(m_db_mutex);
    for (const uint256& seat : SeatsOf(*m_db, measurement_id)) {
        MeasurementInvite invite;
        if (m_db->Read(std::make_pair(DB_INVITE, seat), invite) && invite.invited_user == user) return invite;
    }
    return std::nullopt;
}

size_t CMeasurementDB::CountWaterPricesInRange(const std::string& currency, int64_t start_time, int64_t end_time) const
{
    LOCK(m_db_mutex);
    return CountLane(*m_db, DB_WATER_BY_CURRENCY, currency, start_time, end_time);
}

size_t CMeasurementDB::CountExchangeRatesInRange(const std::string& from_currency, const std::string& to_currency, int64_t start_time, int64_t end_time) const
{
    LOCK(m_db_mutex);
    return CountLane(*m_db, DB_EXCHANGE_BY_PAIR, from_currency + "/" + to_currency, start_time, end_time);
}

size_t CMeasurementDB::CountInvitesInRange(MeasurementType type, const std::string& currency, int64_t start_time, int64_t end_time) const
{
    LOCK(m_db_mutex);
    return CountLane(*m_db, DB_INVITE_BY_LANE, InviteLane(type, currency), start_time, end_time);
}

size_t CMeasurementDB::CountOpenInvitesInRange(MeasurementType type, const std::string& currency, int64_t start_time, int64_t end_time) const
{
    LOCK(m_db_mutex);
    return CountLane(*m_db, DB_INVITE_OPEN_BY_LANE, InviteLane(type, currency), start_time, end_time);
}

size_t CMeasurementDB::EnsureInviteIndex()
{
    LOCK(m_db_mutex);
    if (m_db->Exists(INVITE_INDEX_MARKER)) return 0;
    CDBBatch batch(*m_db);
    size_t indexed{0};
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (iterator->Seek(DB_INVITE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_INVITE) break;
        MeasurementInvite invite;
        if (!iterator->GetValue(invite)) continue;
        batch.Write(InviteKey(invite, key.second), uint8_t{1});
        if (!invite.is_used) batch.Write(OpenInviteKey(invite, key.second), uint8_t{1});
        ++indexed;
    }
    batch.Write(INVITE_INDEX_MARKER, uint8_t{1});
    if (!m_db->WriteBatch(batch, true)) {
        LogPrintf("O Measurement DB: could not write the index of the invitations\n");
        return 0;
    }
    if (indexed > 0) LogPrintf("O Measurement DB: built the index of %d invitations\n", indexed);
    return indexed;
}

void CMeasurementDB::DropInviteIndexForTest()
{
    LOCK(m_db_mutex);
    CDBBatch batch(*m_db);
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    for (const uint8_t prefix : {DB_INVITE_BY_LANE, DB_INVITE_OPEN_BY_LANE}) {
        for (iterator->Seek(prefix); iterator->Valid(); iterator->Next()) {
            RangeKey key;
            if (!iterator->GetKey(key) || key.prefix != prefix) break;
            batch.Erase(key);
        }
    }
    batch.Erase(INVITE_INDEX_MARKER);
    m_db->WriteBatch(batch, true);
}

std::vector<MeasurementInvite> CMeasurementDB::GetUserInvites(const CPubKey& user) const
{
    LOCK(m_db_mutex);
    
    std::vector<MeasurementInvite> user_invites;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_INVITE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_INVITE) {
            break;
        }
        
        MeasurementInvite invite;
        if (iterator->GetValue(invite) && invite.invited_user == user) {
            user_invites.push_back(invite);
        }
    }
    
    return user_invites;
}

std::vector<MeasurementInvite> CMeasurementDB::GetActiveInvites() const
{
    LOCK(m_db_mutex);
    
    int64_t current_time = GetTime();
    std::vector<MeasurementInvite> active_invites;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_INVITE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_INVITE) {
            break;
        }
        
        MeasurementInvite invite;
        if (iterator->GetValue(invite)) {
            if (!invite.is_used && !invite.is_expired && invite.expires_at > current_time) {
                active_invites.push_back(invite);
            }
        }
    }
    
    LogDebug(BCLog::NET, "O Measurement DB: Found %d active invites\n", active_invites.size());
    return active_invites;
}

// ===== Validated URL Operations =====

bool CMeasurementDB::WriteValidatedURL(const uint256& url_id, const ValidatedURL& url)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    batch.Write(std::make_pair(DB_VALIDATED_URL, url_id), url);
    
    return m_db->WriteBatch(batch, true);
}

std::optional<ValidatedURL> CMeasurementDB::ReadValidatedURL(const uint256& url_id) const
{
    LOCK(m_db_mutex);
    
    ValidatedURL url;
    if (m_db->Read(std::make_pair(DB_VALIDATED_URL, url_id), url)) {
        return url;
    }
    
    return std::nullopt;
}

std::vector<ValidatedURL> CMeasurementDB::GetActiveURLs(MeasurementType type, const std::string& currency) const
{
    LOCK(m_db_mutex);
    
    std::vector<ValidatedURL> active_urls;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_VALIDATED_URL); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_VALIDATED_URL) {
            break;
        }
        
        ValidatedURL url;
        if (iterator->GetValue(url)) {
            if (url.is_active && url.type == type && url.currency_code == currency) {
                active_urls.push_back(url);
            }
        }
    }
    
    return active_urls;
}

bool CMeasurementDB::UpdateURLReliability(const uint256& url_id, double reliability_score)
{
    LOCK(m_db_mutex);
    
    auto url_opt = ReadValidatedURL(url_id);
    if (!url_opt.has_value()) {
        return false;
    }
    
    ValidatedURL url = url_opt.value();
    url.reliability_score = reliability_score;
    url.last_checked = GetTime();
    
    return WriteValidatedURL(url_id, url);
}

bool CMeasurementDB::DeactivateURL(const uint256& url_id)
{
    LOCK(m_db_mutex);
    
    auto url_opt = ReadValidatedURL(url_id);
    if (!url_opt.has_value()) {
        return false;
    }
    
    ValidatedURL url = url_opt.value();
    url.is_active = false;
    
    return WriteValidatedURL(url_id, url);
}

// ===== Daily Average Operations =====

bool CMeasurementDB::WriteDailyAverage(const std::string& currency, const std::string& date, const DailyAverage& average)
{
    LOCK(m_db_mutex);
    
    std::string key = currency + "_" + date;
    
    CDBBatch batch(*m_db);
    batch.Write(std::make_pair(DB_DAILY_AVERAGE, key), average);
    
    bool success = m_db->WriteBatch(batch, true);
    
    if (success) {
        LogDebug(BCLog::NET, "O Measurement DB: Wrote daily average %s/%s (price: %.2f, count: %d)\n",
                 currency, date, average.avg_water_price, average.measurement_count);
    }
    
    return success;
}

std::optional<DailyAverage> CMeasurementDB::ReadDailyAverage(const std::string& currency, const std::string& date) const
{
    LOCK(m_db_mutex);
    
    std::string key = currency + "_" + date;
    
    DailyAverage average;
    if (m_db->Read(std::make_pair(DB_DAILY_AVERAGE, key), average)) {
        return average;
    }
    
    return std::nullopt;
}

std::vector<DailyAverage> CMeasurementDB::GetDailyAveragesInRange(
    const std::string& currency, const std::string& start_date, const std::string& end_date) const
{
    LOCK(m_db_mutex);
    
    std::vector<DailyAverage> averages;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    std::string start_key = currency + "_" + start_date;
    std::string end_key = currency + "_" + end_date;
    
    for (iterator->Seek(std::make_pair(DB_DAILY_AVERAGE, start_key)); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, std::string> key;
        if (!iterator->GetKey(key) || key.first != DB_DAILY_AVERAGE) {
            break;
        }
        
        // Check if we've passed the end range
        if (key.second > end_key) {
            break;
        }
        
        DailyAverage average;
        if (iterator->GetValue(average) && average.currency_code == currency) {
            averages.push_back(average);
        }
    }
    
    return averages;
}

std::vector<DailyAverage> CMeasurementDB::GetRecentDailyAverages(const std::string& currency, int days) const
{
    // TODO: Calculate actual date strings for range query
    // For now, iterate and filter by timestamp
    
    LOCK(m_db_mutex);
    
    [[maybe_unused]] int64_t cutoff = GetTime() - (days * 86400);  // TODO: Use for filtering by timestamp
    std::vector<DailyAverage> averages;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_DAILY_AVERAGE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, std::string> key;
        if (!iterator->GetKey(key) || key.first != DB_DAILY_AVERAGE) {
            break;
        }
        
        DailyAverage average;
        if (iterator->GetValue(average) && average.currency_code == currency) {
            // Check if recent enough (approximate via block height or date parsing)
            averages.push_back(average);
            if (averages.size() >= static_cast<size_t>(days)) {
                break;  // Got enough
            }
        }
    }
    
    return averages;
}

// ===== Batch Operations =====

bool CMeasurementDB::BatchWriteWaterPrices(const std::vector<std::pair<uint256, WaterPriceMeasurement>>& batch)
{
    LOCK(m_db_mutex);
    
    CDBBatch db_batch(*m_db);
    
    for (const auto& [id, measurement] : batch) {
        PutWater(*m_db, db_batch, id, measurement);
    }
    
    bool success = m_db->WriteBatch(db_batch, true);
    
    if (success) {
        LogPrintf("O Measurement DB: Batch wrote %d water price measurements\n", batch.size());
    }
    
    return success;
}

bool CMeasurementDB::BatchWriteExchangeRates(const std::vector<std::pair<uint256, ExchangeRateMeasurement>>& batch)
{
    LOCK(m_db_mutex);
    
    CDBBatch db_batch(*m_db);
    
    for (const auto& [id, measurement] : batch) {
        PutRate(*m_db, db_batch, id, measurement);
    }
    
    bool success = m_db->WriteBatch(db_batch, true);
    
    if (success) {
        LogPrintf("O Measurement DB: Batch wrote %d exchange rate measurements\n", batch.size());
    }
    
    return success;
}

bool CMeasurementDB::BatchWriteInvites(const std::vector<std::pair<uint256, MeasurementInvite>>& batch)
{
    LOCK(m_db_mutex);
    
    CDBBatch db_batch(*m_db);
    
    for (const auto& [id, invite] : batch) {
        PutInvite(*m_db, db_batch, id, invite);
    }
    
    bool success = m_db->WriteBatch(db_batch, true);
    
    if (success) {
        LogPrintf("O Measurement DB: Batch wrote %d measurement invites\n", batch.size());
    }
    
    return success;
}

// ===== Query Operations =====

std::vector<uint256> CMeasurementDB::FindMeasurementsBySubmitter(const CPubKey& submitter, MeasurementType type) const
{
    LOCK(m_db_mutex);
    
    std::vector<uint256> measurement_ids;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    uint8_t prefix = (type == MeasurementType::WATER_PRICE) ? DB_WATER_PRICE : DB_EXCHANGE_RATE;
    
    for (iterator->Seek(prefix); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != prefix) {
            break;
        }
        
        if (type == MeasurementType::WATER_PRICE) {
            WaterPriceMeasurement measurement;
            if (iterator->GetValue(measurement) && measurement.submitter == submitter) {
                measurement_ids.push_back(key.second);
            }
        } else if (type == MeasurementType::EXCHANGE_RATE) {
            ExchangeRateMeasurement measurement;
            if (iterator->GetValue(measurement) && measurement.submitter == submitter) {
                measurement_ids.push_back(key.second);
            }
        }
    }
    
    return measurement_ids;
}

std::vector<uint256> CMeasurementDB::FindUnvalidatedMeasurements(MeasurementType type) const
{
    LOCK(m_db_mutex);
    
    std::vector<uint256> unvalidated;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    uint8_t prefix = (type == MeasurementType::WATER_PRICE) ? DB_WATER_PRICE : DB_EXCHANGE_RATE;
    
    for (iterator->Seek(prefix); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != prefix) {
            break;
        }
        
        if (type == MeasurementType::WATER_PRICE) {
            WaterPriceMeasurement measurement;
            if (iterator->GetValue(measurement) && !measurement.is_validated) {
                unvalidated.push_back(key.second);
            }
        } else if (type == MeasurementType::EXCHANGE_RATE) {
            ExchangeRateMeasurement measurement;
            if (iterator->GetValue(measurement) && !measurement.is_validated) {
                unvalidated.push_back(key.second);
            }
        }
    }
    
    return unvalidated;
}

std::vector<uint256> CMeasurementDB::FindMeasurementsByHeight(int start_height, int end_height, MeasurementType type) const
{
    LOCK(m_db_mutex);
    
    std::vector<uint256> measurements;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    uint8_t prefix = (type == MeasurementType::WATER_PRICE) ? DB_WATER_PRICE : DB_EXCHANGE_RATE;
    
    for (iterator->Seek(prefix); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != prefix) {
            break;
        }
        
        if (type == MeasurementType::WATER_PRICE) {
            WaterPriceMeasurement measurement;
            if (iterator->GetValue(measurement)) {
                if (measurement.block_height >= start_height && measurement.block_height <= end_height) {
                    measurements.push_back(key.second);
                }
            }
        } else if (type == MeasurementType::EXCHANGE_RATE) {
            ExchangeRateMeasurement measurement;
            if (iterator->GetValue(measurement)) {
                if (measurement.block_height >= start_height && measurement.block_height <= end_height) {
                    measurements.push_back(key.second);
                }
            }
        }
    }
    
    return measurements;
}

// ===== Statistics =====

size_t CMeasurementDB::GetWaterPriceCount() const
{
    LOCK(m_db_mutex);
    
    size_t count = 0;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_WATER_PRICE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_WATER_PRICE) {
            break;
        }
        count++;
    }
    
    return count;
}

size_t CMeasurementDB::GetExchangeRateCount() const
{
    LOCK(m_db_mutex);
    
    size_t count = 0;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_EXCHANGE_RATE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_EXCHANGE_RATE) {
            break;
        }
        count++;
    }
    
    return count;
}

size_t CMeasurementDB::GetInviteCount() const
{
    LOCK(m_db_mutex);
    
    size_t count = 0;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_INVITE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_INVITE) {
            break;
        }
        count++;
    }
    
    return count;
}

size_t CMeasurementDB::GetActiveInviteCount() const
{
    return GetActiveInvites().size();
}

size_t CMeasurementDB::GetValidatedURLCount() const
{
    LOCK(m_db_mutex);
    
    size_t count = 0;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_VALIDATED_URL); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_VALIDATED_URL) {
            break;
        }
        count++;
    }
    
    return count;
}

std::map<std::string, size_t> CMeasurementDB::GetMeasurementCountByCurrency() const
{
    LOCK(m_db_mutex);
    
    std::map<std::string, size_t> counts;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_WATER_PRICE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_WATER_PRICE) {
            break;
        }
        
        WaterPriceMeasurement measurement;
        if (iterator->GetValue(measurement)) {
            counts[measurement.currency_code]++;
        }
    }
    
    return counts;
}

// ===== Maintenance =====

bool CMeasurementDB::PruneOldMeasurements(int64_t cutoff_timestamp)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    int pruned_water = 0;
    int pruned_exchange = 0;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    // Prune old water price measurements
    for (iterator->Seek(DB_WATER_PRICE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_WATER_PRICE) {
            break;
        }
        
        WaterPriceMeasurement measurement;
        if (iterator->GetValue(measurement) && measurement.timestamp < cutoff_timestamp) {
            batch.Erase(WaterKey(measurement, key.second));
            batch.Erase(std::make_pair(DB_WATER_PRICE, key.second));
            pruned_water++;
        }
    }
    
    // Prune old exchange rate measurements
    for (iterator->Seek(DB_EXCHANGE_RATE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_EXCHANGE_RATE) {
            break;
        }
        
        ExchangeRateMeasurement measurement;
        if (iterator->GetValue(measurement) && measurement.timestamp < cutoff_timestamp) {
            batch.Erase(RateKey(measurement, key.second));
            batch.Erase(std::make_pair(DB_EXCHANGE_RATE, key.second));
            pruned_exchange++;
        }
    }
    
    bool success = m_db->WriteBatch(batch, true);
    
    if (success && (pruned_water > 0 || pruned_exchange > 0)) {
        LogPrintf("O Measurement DB: Pruned %d water prices and %d exchange rates (before %d)\n",
                  pruned_water, pruned_exchange, cutoff_timestamp);
    }
    
    return success;
}

bool CMeasurementDB::PruneExpiredInvites(int64_t current_time)
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    int pruned = 0;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_INVITE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_INVITE) {
            break;
        }
        
        MeasurementInvite invite;
        if (iterator->GetValue(invite)) {
            // Prune if used or expired
            if (invite.is_used || invite.expires_at < current_time) {
                batch.Erase(InviteKey(invite, key.second));
                batch.Erase(OpenInviteKey(invite, key.second));
                batch.Erase(std::make_pair(DB_INVITE, key.second));
                pruned++;
            }
        }
    }
    
    bool success = m_db->WriteBatch(batch, true);
    
    if (success && pruned > 0) {
        LogPrintf("O Measurement DB: Pruned %d expired/used invites\n", pruned);
    }
    
    return success;
}

bool CMeasurementDB::PruneInactiveURLs()
{
    LOCK(m_db_mutex);
    
    CDBBatch batch(*m_db);
    int pruned = 0;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    for (iterator->Seek(DB_VALIDATED_URL); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_VALIDATED_URL) {
            break;
        }
        
        ValidatedURL url;
        if (iterator->GetValue(url)) {
            // Prune if inactive and low reliability
            if (!url.is_active && url.reliability_score < 0.3) {
                batch.Erase(std::make_pair(DB_VALIDATED_URL, key.second));
                pruned++;
            }
        }
    }
    
    bool success = m_db->WriteBatch(batch, true);
    
    if (success && pruned > 0) {
        LogPrintf("O Measurement DB: Pruned %d inactive URLs\n", pruned);
    }
    
    return success;
}

void CMeasurementDB::Compact()
{
    LOCK(m_db_mutex);
    
    LogPrintf("O Measurement DB: Database compaction requested\n");
    LogPrintf("O Measurement DB: Note: Compaction happens automatically via LevelDB\n");
    LogPrintf("O Measurement DB: To force compaction, restart node with -reindex\n");
    
    // Note: CDBWrapper doesn't expose CompactRange publicly
    // Compaction happens automatically in LevelDB
}

size_t CMeasurementDB::EstimateSize() const
{
    LOCK(m_db_mutex);
    return m_db->DynamicMemoryUsage();
}

std::optional<fs::path> CMeasurementDB::StoragePath() const
{
    return m_db->StoragePath();
}

// ===== Backup/Restore =====

bool CMeasurementDB::ExportMeasurements(const fs::path& export_path, MeasurementType type) const
{
    LOCK(m_db_mutex);
    
    try {
        LogPrintf("O Measurement DB: Exporting %s measurements to %s\n",
                  type == MeasurementType::WATER_PRICE ? "water price" : "exchange rate",
                  fs::PathToString(export_path));
        
        // TODO: Implement proper serialization to file
        // For now, just log the operation
        
        return true;
    } catch (const std::exception& e) {
        LogPrintf("O Measurement DB: Export failed: %s\n", e.what());
        return false;
    }
}

bool CMeasurementDB::ImportMeasurements(const fs::path& import_path, MeasurementType type)
{
    LOCK(m_db_mutex);
    
    try {
        LogPrintf("O Measurement DB: Importing %s measurements from %s\n",
                  type == MeasurementType::WATER_PRICE ? "water price" : "exchange rate",
                  fs::PathToString(import_path));
        
        // TODO: Implement proper deserialization from file
        
        return true;
    } catch (const std::exception& e) {
        LogPrintf("O Measurement DB: Import failed: %s\n", e.what());
        return false;
    }
}

bool CMeasurementDB::VerifyIntegrity() const
{
    LOCK(m_db_mutex);
    
    size_t total_water = 0;
    size_t total_exchange = 0;
    size_t corrupted = 0;
    std::unique_ptr<CDBIterator> iterator(m_db->NewIterator());
    
    // Check water prices
    for (iterator->Seek(DB_WATER_PRICE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_WATER_PRICE) {
            break;
        }
        
        total_water++;
        
        WaterPriceMeasurement measurement;
        if (!iterator->GetValue(measurement)) {
            corrupted++;
        }
    }
    
    // Check exchange rates
    for (iterator->Seek(DB_EXCHANGE_RATE); iterator->Valid(); iterator->Next()) {
        std::pair<uint8_t, uint256> key;
        if (!iterator->GetKey(key) || key.first != DB_EXCHANGE_RATE) {
            break;
        }
        
        total_exchange++;
        
        ExchangeRateMeasurement measurement;
        if (!iterator->GetValue(measurement)) {
            corrupted++;
        }
    }
    
    LogPrintf("O Measurement DB: Integrity check - Water: %d, Exchange: %d, Corrupted: %d\n",
              total_water, total_exchange, corrupted);
    
    return corrupted == 0;
}

} // namespace OMeasurement

