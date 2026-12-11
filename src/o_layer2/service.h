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
 * - Not here: other Layer 2 processes and how they agree, any link to Layer 1 (a DEPOSIT / WITHDRAW is a test
 *   credit / debit), reward, quota (anyone with a key may fill the queue up to its fixed size), fees.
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
    Service(const Hash256& instance_id, std::string log_path);

    /** Replay the log. False = the file is there and does not replay; nothing may be served then. */
    bool Load(std::string& error);

    SubmitError Submit(const std::vector<uint8_t>& op_bytes, Hash256& op_id);
    OpInfo GetOp(const Hash256& op_id) const;

    /** False when the table is not strictly ascending by currency with non-zero terms. */
    bool SetRates(const std::vector<Rate>& rates);
    std::vector<Rate> Rates() const;

    MadeBatch MakeBatch();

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

    void Index(const Batch& batch, const BatchResult& result);
    bool AppendLog(uint8_t type, const std::vector<uint8_t>& payload);

    mutable std::mutex m_mutex;
    PaymentState m_state;
    std::string m_log_path;
    std::vector<Rate> m_rates;
    std::vector<QueuedOp> m_queue;
    std::map<Hash256, OpInfo> m_ops;
    std::map<Hash256, PaymentRequest> m_requests;
};

} // namespace o_layer2

#endif // BITCOIN_O_LAYER2_SERVICE_H
