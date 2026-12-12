// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <o_layer2/service.h>

#include <crypto/sha256.h>
#include <o_layer2/op_auth.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace o_layer2 {

namespace {

constexpr uint8_t LOG_BATCH = 'B';
constexpr uint8_t LOG_REQUEST = 'R';
constexpr uint8_t REQUEST_MAGIC[4] = {'O', 'L', '2', 'R'};
constexpr size_t REQUEST_FIXED_SIZE = 32 + 32 + 4 + 8 + 2; // id, payee, currency, amount, reference length

Hash256 Sha256(const std::vector<uint8_t>& bytes)
{
    Hash256 out;
    CSHA256().Write(bytes.data(), bytes.size()).Finalize(out.data());
    return out;
}

void PutLE(std::vector<uint8_t>& v, uint64_t x, int bytes)
{
    for (int i = 0; i < bytes; ++i) v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}

uint64_t GetLE(const std::vector<uint8_t>& v, size_t pos, int bytes)
{
    uint64_t x = 0;
    for (int i = 0; i < bytes; ++i) x |= static_cast<uint64_t>(v[pos + i]) << (8 * i);
    return x;
}

std::vector<uint8_t> SerializeRequest(const PaymentRequest& r)
{
    std::vector<uint8_t> v;
    v.insert(v.end(), r.id.begin(), r.id.end());
    v.insert(v.end(), r.payee.begin(), r.payee.end());
    PutLE(v, r.currency, 4);
    PutLE(v, static_cast<uint64_t>(r.amount), 8);
    PutLE(v, r.reference.size(), 2);
    v.insert(v.end(), r.reference.begin(), r.reference.end());
    return v;
}

bool ParseRequest(const std::vector<uint8_t>& v, PaymentRequest& r)
{
    if (v.size() < REQUEST_FIXED_SIZE) return false;
    for (size_t i = 0; i < 32; ++i) r.id[i] = v[i];
    for (size_t i = 0; i < 32; ++i) r.payee[i] = v[32 + i];
    r.currency = static_cast<CurrencyId>(GetLE(v, 64, 4));
    r.amount = static_cast<Amount>(GetLE(v, 68, 8));
    const size_t n = GetLE(v, 76, 2);
    if (v.size() != REQUEST_FIXED_SIZE + n || n > Service::MAX_REFERENCE_SIZE || r.amount <= 0) return false;
    r.reference.assign(v.begin() + static_cast<std::ptrdiff_t>(REQUEST_FIXED_SIZE), v.end());
    return true;
}

bool RatesWellFormed(const std::vector<Rate>& rates)
{
    for (size_t i = 0; i < rates.size(); ++i) {
        if (rates[i].num == 0 || rates[i].den == 0) return false;
        if (i > 0 && rates[i - 1].currency >= rates[i].currency) return false;
    }
    return true;
}

constexpr uint8_t ANNOUNCEMENT_MAGIC[4] = {'O', 'L', '2', 'N'};
constexpr uint8_t ANNOUNCEMENT_VERSION = 1;
constexpr size_t ANNOUNCEMENT_FIXED_SIZE = 4 + 1 + 32 + 8 + 32 + 32 + 32 + 4;

bool IsZero(const Hash256& h)
{
    for (uint8_t b : h) {
        if (b != 0) return false;
    }
    return true;
}

} // namespace

std::vector<uint8_t> SerializeAnnouncement(const Announcement& a)
{
    std::vector<uint8_t> v(ANNOUNCEMENT_MAGIC, ANNOUNCEMENT_MAGIC + 4);
    v.push_back(ANNOUNCEMENT_VERSION);
    v.insert(v.end(), a.instance.begin(), a.instance.end());
    PutLE(v, a.number, 8);
    v.insert(v.end(), a.prev_batch_hash.begin(), a.prev_batch_hash.end());
    v.insert(v.end(), a.prev_root.begin(), a.prev_root.end());
    v.insert(v.end(), a.post_root.begin(), a.post_root.end());
    PutLE(v, a.batch.size(), 4);
    v.insert(v.end(), a.batch.begin(), a.batch.end());
    return v;
}

bool ParseAnnouncement(const std::vector<uint8_t>& v, Announcement& out)
{
    if (v.size() < ANNOUNCEMENT_FIXED_SIZE) return false;
    for (size_t i = 0; i < 4; ++i) {
        if (v[i] != ANNOUNCEMENT_MAGIC[i]) return false;
    }
    if (v[4] != ANNOUNCEMENT_VERSION) return false;
    size_t pos = 5;
    for (size_t i = 0; i < 32; ++i) out.instance[i] = v[pos + i];
    pos += 32;
    out.number = GetLE(v, pos, 8);
    pos += 8;
    for (size_t i = 0; i < 32; ++i) out.prev_batch_hash[i] = v[pos + i];
    pos += 32;
    for (size_t i = 0; i < 32; ++i) out.prev_root[i] = v[pos + i];
    pos += 32;
    for (size_t i = 0; i < 32; ++i) out.post_root[i] = v[pos + i];
    pos += 32;
    const size_t n = GetLE(v, pos, 4);
    pos += 4;
    if (v.size() - pos != n) return false;
    out.batch.assign(v.begin() + static_cast<std::ptrdiff_t>(pos), v.end());
    return true;
}

Service::Service(const Hash256& instance_id, std::string log_path, Role role) : m_state(instance_id), m_log_path(std::move(log_path)), m_role(role) {}

// A batch that applied (made here, received, or replayed from the log): keep its bytes and roots, index its operations.
// Call BEFORE m_state moves to the state after the batch.
void Service::Hold(const std::vector<uint8_t>& bytes, const Batch& batch, const BatchResult& result)
{
    m_batches.push_back(HeldBatch{bytes, result.batch_hash, batch.prev_root, result.root});
    Index(batch, result);
}

bool Service::AppendLog(uint8_t type, const std::vector<uint8_t>& payload)
{
    if (m_log_path.empty()) return true;
    std::vector<uint8_t> record;
    record.push_back(type);
    PutLE(record, payload.size(), 4);
    record.insert(record.end(), payload.begin(), payload.end());
    std::ofstream f(m_log_path, std::ios::binary | std::ios::app);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(record.data()), static_cast<std::streamsize>(record.size()));
    f.flush();
    return static_cast<bool>(f);
}

bool Service::Load(std::string& error)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_log_path.empty()) return true;
    std::error_code ec;
    if (!std::filesystem::exists(m_log_path, ec)) return true;

    std::vector<uint8_t> bytes;
    {
        std::ifstream f(m_log_path, std::ios::binary);
        if (!f) {
            error = "cannot read " + m_log_path;
            return false;
        }
        bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }

    size_t pos = 0;
    while (bytes.size() - pos >= 5) {
        const uint8_t type = bytes[pos];
        const size_t size = GetLE(bytes, pos + 1, 4);
        if (bytes.size() - pos - 5 < size) break; // a record cut short (the node stopped while writing it)
        const std::vector<uint8_t> payload(bytes.begin() + static_cast<std::ptrdiff_t>(pos + 5), bytes.begin() + static_cast<std::ptrdiff_t>(pos + 5 + size));
        if (type == LOG_BATCH) {
            Batch batch;
            const BatchResult r = m_state.ApplyBatch(payload);
            if (r.error != BatchError::NONE || !ParseBatch(payload, batch)) {
                error = "batch " + std::to_string(m_state.BatchCount() + 1) + " of " + m_log_path + " does not apply";
                return false;
            }
            m_rates = batch.rates;
            Hold(payload, batch, r);
        } else if (type == LOG_REQUEST) {
            PaymentRequest request;
            if (!ParseRequest(payload, request) || m_requests.count(request.id) != 0) {
                error = "a payment request of " + m_log_path + " cannot be read";
                return false;
            }
            m_requests[request.id] = request;
        } else {
            error = "unknown record in " + m_log_path;
            return false;
        }
        pos += 5 + size;
    }
    if (pos != bytes.size()) {
        // Drop the cut record, so that the next one is not written after it.
        std::filesystem::resize_file(m_log_path, pos, ec);
        if (ec) {
            error = "cannot cut the unfinished end of " + m_log_path;
            return false;
        }
    }
    return true;
}

SubmitError Service::Submit(const std::vector<uint8_t>& op_bytes, Hash256& op_id)
{
    Op op;
    if (!ParseOp(op_bytes, op)) return SubmitError::MALFORMED;
    op_id = Sha256(op_bytes);

    std::lock_guard<std::mutex> lock(m_mutex);
    if (op.from != AccountOfKey(op.auth.alg, op.auth.key) || !VerifyAuth(op.auth, OpSigningHash(m_state.InstanceId(), op))) return SubmitError::BAD_SIGNATURE;
    const auto known = m_ops.find(op_id);
    if (known != m_ops.end() && known->second.state != OpState::FAILED) return SubmitError::ALREADY_KNOWN;
    if (m_queue.size() >= MAX_QUEUE) return SubmitError::QUEUE_FULL;
    m_queue.push_back({op_id, std::move(op)});
    m_ops[op_id] = OpInfo{OpState::QUEUED, 0, 0, OpStatus::OK};
    return SubmitError::NONE;
}

OpInfo Service::GetOp(const Hash256& op_id) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_ops.find(op_id);
    return it == m_ops.end() ? OpInfo{} : it->second;
}

bool Service::SetRates(const std::vector<Rate>& rates)
{
    if (m_role != Role::MAKER || !RatesWellFormed(rates)) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rates = rates;
    return true;
}

std::vector<Rate> Service::Rates() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_rates;
}

// What a batch did, operation by operation: the status of each, and the payment requests it paid.
void Service::Index(const Batch& batch, const BatchResult& result)
{
    std::map<CurrencyId, Rate> rates;
    for (const Rate& r : batch.rates) rates[r.currency] = r;

    for (size_t i = 0; i < batch.ops.size(); ++i) {
        const Op& op = batch.ops[i];
        const OpStatus status = result.statuses[i];
        const Hash256 id = Sha256(SerializeOp(op));
        m_ops[id] = OpInfo{status == OpStatus::OK ? OpState::APPLIED : OpState::FAILED, batch.number, static_cast<uint32_t>(i), status};

        if (status != OpStatus::OK || (op.type != OpType::PAY && op.type != OpType::PAY_CONVERT) || IsZero(op.reference)) continue;
        const auto it = m_requests.find(op.reference);
        if (it == m_requests.end()) continue;
        PaymentRequest& request = it->second;
        if (request.paid || op.to != request.payee) continue;
        CurrencyId delivered_currency = op.currency;
        Amount delivered = op.amount;
        if (op.type == OpType::PAY_CONVERT) {
            delivered_currency = op.recv_currency;
            // the same figure the executor credited: the operation is OK, so both rates are in the table
            if (!ConvertFloor(op.amount, rates[op.currency], rates[op.recv_currency], delivered)) continue;
        }
        if (delivered_currency != request.currency || delivered < request.amount) continue;
        request.paid = true;
        request.paid_batch = batch.number;
        request.paid_op = id;
        request.payer = op.from;
        request.received = delivered;
    }
}

MadeBatch Service::MakeBatch()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    MadeBatch made;
    if (m_role != Role::MAKER) {
        made.error = "this node is a follower: only the batch maker makes batches";
        return made;
    }
    if (m_queue.empty()) return made;

    const size_t n = m_queue.size() < MAX_BATCH_OPS ? m_queue.size() : MAX_BATCH_OPS;
    Batch batch;
    batch.number = m_state.BatchCount() + 1;
    batch.prev_root = m_state.Root();
    batch.rates = m_rates;
    for (size_t i = 0; i < n; ++i) batch.ops.push_back(m_queue[i].op);
    const std::vector<uint8_t> bytes = SerializeBatch(batch);

    // On a copy first: the state changes only once the batch is known to apply and is in the log.
    PaymentState next = m_state;
    const BatchResult result = next.ApplyBatch(bytes);
    if (result.error != BatchError::NONE) {
        made.error = "the batch maker built a batch that does not apply (a fault of this code)";
        return made;
    }
    if (!AppendLog(LOG_BATCH, bytes)) {
        made.error = "cannot write " + m_log_path;
        return made;
    }
    m_state = std::move(next);
    m_queue.erase(m_queue.begin(), m_queue.begin() + static_cast<std::ptrdiff_t>(n));
    Hold(bytes, batch, result);

    made.made = true;
    made.number = batch.number;
    made.operations = n;
    for (OpStatus s : result.statuses) made.applied += s == OpStatus::OK ? 1 : 0;
    made.root = result.root;
    return made;
}

bool Service::GetAnnouncement(uint64_t number, std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (number == 0 || number > m_batches.size()) return false;
    const HeldBatch& held = m_batches[number - 1];
    Announcement a;
    a.instance = m_state.InstanceId();
    a.number = number;
    if (number > 1) a.prev_batch_hash = m_batches[number - 2].hash;
    a.prev_root = held.prev_root;
    a.post_root = held.post_root;
    a.batch = held.bytes;
    out = SerializeAnnouncement(a);
    return true;
}

ReceiveResult Service::Refuse(ReceiveResult r, const Hash256& batch_hash)
{
    m_in_step = false;
    ++m_refusals;
    m_last_reason = r.error;
    m_last_batch_error = r.batch_error;
    m_last_refused_number = r.number;
    m_last_refused_hash = batch_hash;
    return r;
}

ReceiveResult Service::ReceiveBatch(const std::vector<uint8_t>& announcement_bytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    ReceiveResult r;
    r.root = m_state.Root();
    if (m_role != Role::FOLLOWER) {
        r.error = ReceiveError::NOT_FOLLOWER;
        return r;
    }
    const auto refuse = [&](ReceiveError e, const Hash256& hash) {
        r.error = e;
        return Refuse(r, hash);
    };

    Announcement a;
    if (!ParseAnnouncement(announcement_bytes, a)) return refuse(ReceiveError::MALFORMED, Hash256{});
    r.number = a.number;
    const Hash256 hash = Sha256(a.batch);
    if (a.instance != m_state.InstanceId()) return refuse(ReceiveError::WRONG_INSTANCE, hash);
    Batch batch;
    if (!ParseBatch(a.batch, batch)) return refuse(ReceiveError::MALFORMED, hash);
    if (batch.number != a.number || batch.prev_root != a.prev_root) return refuse(ReceiveError::INCONSISTENT, hash);

    const uint64_t held = m_batches.size();
    if (a.number >= 1 && a.number <= held) {
        if (m_batches[a.number - 1].hash == hash) {
            r.error = ReceiveError::ALREADY_HELD;
            return r;
        }
        return refuse(ReceiveError::CONFLICT, hash);
    }
    if (a.number != held + 1) return refuse(ReceiveError::GAP, hash);
    if (a.prev_batch_hash != (held == 0 ? Hash256{} : m_batches[held - 1].hash)) return refuse(ReceiveError::WRONG_PREVIOUS_BATCH, hash);
    if (a.prev_root != m_state.Root()) return refuse(ReceiveError::WRONG_PREV_ROOT, hash);

    // Re-run on a copy: every signature is checked again by the executor, nothing is taken from the maker's word.
    PaymentState next = m_state;
    const BatchResult result = next.ApplyBatch(a.batch);
    if (result.error != BatchError::NONE) {
        r.batch_error = result.error;
        return refuse(ReceiveError::BATCH_REFUSED, hash);
    }
    if (result.root != a.post_root) return refuse(ReceiveError::ROOT_MISMATCH, hash);
    if (!AppendLog(LOG_BATCH, a.batch)) {
        r.error = ReceiveError::LOG_FAILED; // this node's own fault, not a word against the batch
        return r;
    }

    m_state = std::move(next);
    m_rates = batch.rates;
    Hold(a.batch, batch, result);
    // What waited here for the maker and is now in a batch leaves the queue.
    std::vector<QueuedOp> still;
    for (QueuedOp& q : m_queue) {
        const auto it = m_ops.find(q.id);
        if (it != m_ops.end() && it->second.state == OpState::QUEUED) still.push_back(std::move(q));
    }
    m_queue = std::move(still);
    m_in_step = true;

    r.operations = batch.ops.size();
    for (OpStatus s : result.statuses) r.applied += s == OpStatus::OK ? 1 : 0;
    r.root = result.root;
    return r;
}

ReplicationView Service::Replication() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    ReplicationView v;
    v.role = m_role;
    v.last_batch = m_batches.size();
    if (!m_batches.empty()) v.last_batch_hash = m_batches.back().hash;
    v.in_step = m_in_step;
    v.refusals = m_refusals;
    v.last_reason = m_last_reason;
    v.last_batch_error = m_last_batch_error;
    v.last_refused_number = m_last_refused_number;
    v.last_refused_hash = m_last_refused_hash;
    return v;
}

std::vector<std::vector<uint8_t>> Service::PendingOps() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::vector<uint8_t>> out;
    for (const QueuedOp& q : m_queue) out.push_back(SerializeOp(q.op));
    return out;
}

bool Service::CreateRequest(const AccountId& payee, CurrencyId currency, Amount amount, const std::string& reference, PaymentRequest& out)
{
    if (amount <= 0 || reference.size() > MAX_REFERENCE_SIZE) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    PaymentRequest request;
    request.payee = payee;
    request.currency = currency;
    request.amount = amount;
    request.reference = reference;

    // The id: this instance, the request, and its rank among the requests (two equal requests get two ids).
    std::vector<uint8_t> v(REQUEST_MAGIC, REQUEST_MAGIC + 4);
    const Hash256 instance = m_state.InstanceId();
    v.insert(v.end(), instance.begin(), instance.end());
    PutLE(v, m_requests.size(), 8);
    const std::vector<uint8_t> body = SerializeRequest(request);
    v.insert(v.end(), body.begin() + 32, body.end());
    request.id = Sha256(v);
    if (m_requests.count(request.id) != 0) return false;

    if (!AppendLog(LOG_REQUEST, SerializeRequest(request))) return false;
    m_requests[request.id] = request;
    out = request;
    return true;
}

bool Service::GetRequest(const Hash256& id, PaymentRequest& out) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_requests.find(id);
    if (it == m_requests.end()) return false;
    out = it->second;
    return true;
}

Hash256 Service::InstanceId() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state.InstanceId();
}

Hash256 Service::Root() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state.Root();
}

uint64_t Service::BatchCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state.BatchCount();
}

size_t Service::Queued() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_queue.size();
}

AccountView Service::GetAccount(const AccountId& account) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    AccountView view;
    view.nonce = m_state.Nonce(account);
    view.converter = m_state.IsConverter(account);
    view.balances = m_state.Balances(account);
    return view;
}

} // namespace o_layer2
