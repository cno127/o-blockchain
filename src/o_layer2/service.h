// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_O_LAYER2_SERVICE_H
#define BITCOIN_O_LAYER2_SERVICE_H

#include <o_layer2/payment_state.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

/**
 * O Layer 2 PROTOTYPE, second part, step 2: what a node runs behind the test option -olayer2prototype.
 *
 * One payment state, one queue of signed operations, ONE batch maker (the article allows a single one "for testing
 * without real value"), and the payment requests of merchants. The commands of rpc/o_layer2_rpc.cpp are a thin layer
 * over this class; it has no node, chain or RPC include, so it is tested as plain logic.
 *
 * - The service never signs: an operation arrives as the bytes its account signed (SerializeOp) and is checked
 *   (byte form, key = account, signature for THIS instance) before it may wait in the queue. A batch therefore never
 *   holds a bad signature.
 * - MakeBatch turns the queue, in arrival order, into the next batch, with the rate table last given (SetRates: a
 *   stand-in for the Layer 1 reference rates, whose place is not decided). When a batch is made (on a command, as
 *   here, or by a clock or a Layer 1 block) is not decided either.
 * - A payment request is a merchant's note: payee, currency, amount, the merchant's own reference. Its id is what
 *   the payer puts in the `reference` field of the payment. The request is paid by the first applied payment to
 *   that payee, with that id, that delivers at least the amount in that currency.
 * - Storage: every batch made and every request created is appended to one log file, and a restart replays it
 *   (the same replay any other node would do). The queue is not stored. No sync to disk is forced: this is not
 *   crash safety. A batch is applied to a COPY of the state first, so the cost of a batch grows with the state.
 * - Step 3, several processes: an instance is THE batch maker or a follower (Role). The maker's batches leave it as
 *   announcements (the batch bytes plus what the maker says about them: its number, the batch before it, the root
 *   before and the root after). A follower takes an announcement through ReceiveBatch: it re-runs every operation
 *   with the same executor (every signature checked again), and applies the batch only when its own root is the
 *   one announced. Anything else is refused, recorded (Replication) and leaves the follower on its last good state.
 *   A follower makes no batch and sets no rates; an operation submitted to it is checked and held (PendingOps) for
 *   whatever carries it to the maker. How the bytes travel is not this class's business.
 * - Not here: who operates the batch maker, how it is chosen or replaced, what the network does about a maker that
 *   is wrong (an announcement is NOT signed by the maker: nothing here says who the maker is), any link to Layer 1
 *   (a DEPOSIT / WITHDRAW is a test credit / debit), reward, quota (anyone with a key may fill the queue up to its
 *   fixed size), fees.
 */
namespace o_layer2 {

enum class SubmitError : uint8_t {
    NONE = 0,
    MALFORMED = 1,     //!< not the byte form of one operation
    BAD_SIGNATURE = 2, //!< not signed by the account it names, for this instance
    ALREADY_KNOWN = 3, //!< the same bytes wait in the queue or were applied
    QUEUE_FULL = 4,
};

enum class OpState : uint8_t {
    UNKNOWN = 0,
    QUEUED = 1,
    APPLIED = 2, //!< in a batch, status OK
    FAILED = 3,  //!< in a batch, with a status that is not OK: nothing moved, the same bytes may be submitted again
};

struct OpInfo {
    OpState state{OpState::UNKNOWN};
    uint64_t batch{0};    //!< APPLIED, FAILED
    uint32_t position{0}; //!< in that batch
    OpStatus status{OpStatus::OK};
};

struct PaymentRequest {
    Hash256 id{};
    AccountId payee{};
    CurrencyId currency{0};
    Amount amount{0};
    std::string reference; //!< the merchant's own text (an order number), at most MAX_REFERENCE_SIZE bytes
    bool paid{false};
    uint64_t paid_batch{0};
    Hash256 paid_op{};
    AccountId payer{};
    Amount received{0}; //!< what the payment delivered (>= amount)
};

struct MadeBatch {
    bool made{false}; //!< false: the queue was empty, or the log could not be written (see `error`)
    std::string error;
    uint64_t number{0};
    size_t operations{0};
    size_t applied{0};
    Hash256 root{};
};

enum class Role : uint8_t {
    MAKER = 0,    //!< makes the batches (exactly one per test network, by configuration)
    FOLLOWER = 1, //!< re-runs the maker's batches
};

/** What the batch maker says about one batch, and the batch. One byte form (SerializeAnnouncement). */
struct Announcement {
    Hash256 instance{};
    uint64_t number{0};        //!< the batch's number
    Hash256 prev_batch_hash{}; //!< SHA256 of the bytes of batch number - 1; zero for the first batch
    Hash256 prev_root{};       //!< root of the state the batch applies to
    Hash256 post_root{};       //!< root of the state after the batch, as the maker calculated it
    std::vector<uint8_t> batch; //!< the batch bytes (SerializeBatch)
};

/** "OL2N", version, instance, number, hash of the batch before, root before, root after, batch length, batch. */
std::vector<uint8_t> SerializeAnnouncement(const Announcement& a);
/** Strict: nothing after the end, the length field exact. Does not look inside the batch. */
bool ParseAnnouncement(const std::vector<uint8_t>& bytes, Announcement& out);

enum class ReceiveError : uint8_t {
    NONE = 0,                 //!< re-run, same root, applied
    ALREADY_HELD = 1,         //!< the very batch this node holds under that number: nothing to do, not a refusal
    NOT_FOLLOWER = 2,         //!< the batch maker takes no batch from anyone
    MALFORMED = 3,            //!< not the byte form of an announcement, or its batch is not the byte form of a batch
    WRONG_INSTANCE = 4,       //!< made for another instance
    INCONSISTENT = 5,         //!< the announcement's number or root before is not the one written in its batch
    CONFLICT = 6,             //!< a different batch under a number this node already holds
    GAP = 7,                  //!< not the next batch: one or more batches before it are missing here
    WRONG_PREVIOUS_BATCH = 8, //!< the batch it names before it is not the one this node holds
    WRONG_PREV_ROOT = 9,      //!< built on a state that is not this node's
    BATCH_REFUSED = 10,       //!< the executor refuses the batch (see batch_error: a signature that does not verify)
    ROOT_MISMATCH = 11,       //!< re-run here, the batch gives another root than the one announced
    LOG_FAILED = 12,          //!< the batch is good but could not be stored: not applied
};

struct ReceiveResult {
    ReceiveError error{ReceiveError::NONE};
    BatchError batch_error{BatchError::NONE}; //!< BATCH_REFUSED
    uint64_t number{0};                       //!< the number the announcement carries (0 when unreadable)
    size_t operations{0};
    size_t applied{0};
    Hash256 root{}; //!< this node's root after the call
};

/** Where a follower stands. A maker answers role MAKER, in_step true, no refusal. */
struct ReplicationView {
    Role role{Role::MAKER};
    uint64_t last_batch{0};
    Hash256 last_batch_hash{};
    bool in_step{true};        //!< false from a refusal until the next batch applies
    uint64_t refusals{0};      //!< since the process started (not stored)
    ReceiveError last_reason{ReceiveError::NONE};
    BatchError last_batch_error{BatchError::NONE};
    uint64_t last_refused_number{0};
    Hash256 last_refused_hash{}; //!< SHA256 of the refused batch bytes (zero when unreadable)
};

struct AccountView {
    uint64_t nonce{0};
    bool converter{false};
    std::vector<std::pair<CurrencyId, Amount>> balances;
};

class Service
{
public:
    static constexpr size_t MAX_QUEUE = 10000;
    static constexpr size_t MAX_BATCH_OPS = 1000;
    static constexpr size_t MAX_REFERENCE_SIZE = 64;

    /** `log_path` empty = nothing is stored. */
    Service(const Hash256& instance_id, std::string log_path, Role role = Role::MAKER);

    /** Replay the log. False = the file is there and does not replay; nothing may be served then. */
    bool Load(std::string& error);

    SubmitError Submit(const std::vector<uint8_t>& op_bytes, Hash256& op_id);
    OpInfo GetOp(const Hash256& op_id) const;

    /** False when the table is not strictly ascending by currency with non-zero terms, or on a follower (its rates are the last batch's). */
    bool SetRates(const std::vector<Rate>& rates);
    std::vector<Rate> Rates() const;

    /** Maker only: a follower makes no batch (`error` says so). */
    MadeBatch MakeBatch();

    Role GetRole() const { return m_role; }
    /** The announcement of a batch this node holds (made, received or replayed). False when it holds no such batch. */
    bool GetAnnouncement(uint64_t number, std::vector<uint8_t>& out) const;
    /** Follower only: re-run the announced batch and apply it when the result is the root announced. */
    ReceiveResult ReceiveBatch(const std::vector<uint8_t>& announcement_bytes);
    ReplicationView Replication() const;
    /** The signed operations waiting here, in arrival order, as submitted (on a follower: to be carried to the maker). */
    std::vector<std::vector<uint8_t>> PendingOps() const;

    /** False when the amount is not positive, the reference too long, or the log cannot be written. */
    bool CreateRequest(const AccountId& payee, CurrencyId currency, Amount amount, const std::string& reference, PaymentRequest& out);
    bool GetRequest(const Hash256& id, PaymentRequest& out) const;

    Hash256 InstanceId() const;
    Hash256 Root() const;
    uint64_t BatchCount() const;
    size_t Queued() const;
    AccountView GetAccount(const AccountId& account) const;

private:
    struct QueuedOp {
        Hash256 id;
        Op op;
    };

    struct HeldBatch {
        std::vector<uint8_t> bytes;
        Hash256 hash;
        Hash256 prev_root;
        Hash256 post_root;
    };

    void Index(const Batch& batch, const BatchResult& result);
    void Hold(const std::vector<uint8_t>& bytes, const Batch& batch, const BatchResult& result);
    ReceiveResult Refuse(ReceiveResult r, const Hash256& batch_hash);
    bool AppendLog(uint8_t type, const std::vector<uint8_t>& payload);

    mutable std::mutex m_mutex;
    PaymentState m_state;
    std::string m_log_path;
    std::vector<Rate> m_rates;
    std::vector<QueuedOp> m_queue;
    std::map<Hash256, OpInfo> m_ops;
    std::map<Hash256, PaymentRequest> m_requests;
    const Role m_role;
    std::vector<HeldBatch> m_batches; //!< every batch applied, in memory (a prototype: grows with the history)
    bool m_in_step{true};
    uint64_t m_refusals{0};
    ReceiveError m_last_reason{ReceiveError::NONE};
    BatchError m_last_batch_error{BatchError::NONE};
    uint64_t m_last_refused_number{0};
    Hash256 m_last_refused_hash{};
};

} // namespace o_layer2

#endif // BITCOIN_O_LAYER2_SERVICE_H
