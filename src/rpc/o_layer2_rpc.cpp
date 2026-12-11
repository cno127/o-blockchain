// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <rpc/o_layer2_rpc.h>

#include <crypto/sha256.h>
#include <o_layer2/service.h>
#include <rpc/protocol.h>
#include <rpc/register.h>
#include <rpc/request.h>
#include <rpc/server.h>
#include <rpc/util.h>
#include <uint256.h>
#include <univalue.h>
#include <util/strencodings.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// The Layer 2 PROTOTYPE commands, for a wallet and for a merchant. They exist only to exercise the prototype on a test
// network: the node holds one in-process instance (o_layer2/service.h), never signs for anyone, and nothing here
// touches Layer 1 coins.

namespace {

using o_layer2::Hash256;

std::unique_ptr<o_layer2::Service> g_o_layer2;

const std::string PROTOTYPE_NOTE =
    "\nLayer 2 PROTOTYPE, test networks only (node option -olayer2prototype=1). Deposits and withdrawals are test credits\n"
    "with no link to Layer 1 coins. An amount is a whole number of the currency's smallest unit, and a currency is a\n"
    "test number, not yet an entry of the currency registry.\n";

o_layer2::Service& EnsureLayer2()
{
    if (!g_o_layer2) {
        throw JSONRPCError(RPC_MISC_ERROR, "The Layer 2 prototype is off. Start the node with -olayer2prototype=1 (test networks only).");
    }
    return *g_o_layer2;
}

std::string Hex(const Hash256& h) { return HexStr(h); }

Hash256 ParseHash(const UniValue& v, const std::string& name)
{
    const std::vector<unsigned char> bytes = ParseHexV(v, name);
    if (bytes.size() != 32) throw JSONRPCError(RPC_INVALID_PARAMETER, name + " must be 32 bytes (64 hex characters)");
    Hash256 h;
    for (size_t i = 0; i < 32; ++i) h[i] = bytes[i];
    return h;
}

const char* StatusName(o_layer2::OpStatus s)
{
    switch (s) {
    case o_layer2::OpStatus::OK: return "ok";
    case o_layer2::OpStatus::BAD_AMOUNT: return "bad_amount";
    case o_layer2::OpStatus::BAD_NONCE: return "bad_nonce";
    case o_layer2::OpStatus::BAD_PARTIES: return "bad_parties";
    case o_layer2::OpStatus::INSUFFICIENT_FUNDS: return "insufficient_funds";
    case o_layer2::OpStatus::NO_RATE: return "no_rate";
    case o_layer2::OpStatus::BELOW_WORST_RATE: return "below_worst_rate";
    case o_layer2::OpStatus::NOT_CONVERTER: return "not_converter";
    case o_layer2::OpStatus::CONVERTER_INSUFFICIENT: return "converter_insufficient";
    case o_layer2::OpStatus::AMOUNT_OVERFLOW: return "amount_overflow";
    }
    return "unknown";
}

UniValue RequestToJson(const o_layer2::PaymentRequest& r)
{
    UniValue o(UniValue::VOBJ);
    o.pushKV("request_id", Hex(r.id));
    o.pushKV("payee", Hex(r.payee));
    o.pushKV("currency", static_cast<uint64_t>(r.currency));
    o.pushKV("amount", r.amount);
    o.pushKV("reference", r.reference);
    o.pushKV("paid", r.paid);
    o.pushKV("batch", r.paid_batch);
    o.pushKV("operation_id", r.paid ? Hex(r.paid_op) : "");
    o.pushKV("payer", r.paid ? Hex(r.payer) : "");
    o.pushKV("received", r.received);
    return o;
}

std::vector<RPCResult> RequestResultDoc()
{
    return {
        {RPCResult::Type::STR_HEX, "request_id", "Id of the request: what the payer puts in the reference field of the payment"},
        {RPCResult::Type::STR_HEX, "payee", "Account to be paid"},
        {RPCResult::Type::NUM, "currency", "Currency to be received"},
        {RPCResult::Type::NUM, "amount", "Amount to be received, in the currency's smallest unit"},
        {RPCResult::Type::STR, "reference", "The merchant's own reference"},
        {RPCResult::Type::BOOL, "paid", "Whether an applied payment delivered at least the amount to the payee under this id"},
        {RPCResult::Type::NUM, "batch", "Number of the batch that holds the payment (0 while not paid)"},
        {RPCResult::Type::STR, "operation_id", "Id of the payment (empty while not paid)"},
        {RPCResult::Type::STR, "payer", "Account that paid (empty while not paid)"},
        {RPCResult::Type::NUM, "received", "Amount the payment delivered (0 while not paid)"},
    };
}

RPCHelpMan l2getstate()
{
    return RPCHelpMan{
        "l2getstate",
        "The Layer 2 prototype instance of this node: its id, the number of batches applied and the root of its state.\n"
        "A wallet needs the instance id to sign an operation.\n" + PROTOTYPE_NOTE,
        {},
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "instance", "Id of this instance (part of what every operation signs)"},
                {RPCResult::Type::NUM, "batch_count", "Number of batches applied"},
                {RPCResult::Type::STR_HEX, "root", "Root of the state after the last batch"},
                {RPCResult::Type::NUM, "queued", "Operations waiting for the next batch"},
                {RPCResult::Type::ARR, "rates", "The rate table the next batch will carry (set by l2setrates)",
                {
                    {RPCResult::Type::OBJ, "", "",
                    {
                        {RPCResult::Type::NUM, "currency", "Currency"},
                        {RPCResult::Type::NUM, "num", "Value of one smallest unit in the common reference: numerator"},
                        {RPCResult::Type::NUM, "den", "Denominator"},
                    }},
                }},
            }
        },
        RPCExamples{HelpExampleCli("l2getstate", "") + HelpExampleRpc("l2getstate", "")},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            o_layer2::Service& l2 = EnsureLayer2();
            UniValue o(UniValue::VOBJ);
            o.pushKV("instance", Hex(l2.InstanceId()));
            o.pushKV("batch_count", l2.BatchCount());
            o.pushKV("root", Hex(l2.Root()));
            o.pushKV("queued", static_cast<uint64_t>(l2.Queued()));
            UniValue rates(UniValue::VARR);
            for (const o_layer2::Rate& r : l2.Rates()) {
                UniValue e(UniValue::VOBJ);
                e.pushKV("currency", static_cast<uint64_t>(r.currency));
                e.pushKV("num", static_cast<uint64_t>(r.num));
                e.pushKV("den", static_cast<uint64_t>(r.den));
                rates.push_back(std::move(e));
            }
            o.pushKV("rates", std::move(rates));
            return o;
        },
    };
}

RPCHelpMan l2getaccount()
{
    return RPCHelpMan{
        "l2getaccount",
        "State of one Layer 2 account: its nonce (the number its next operation must carry) and what it holds.\n"
        "An account that never appeared has nonce 0 and holds nothing.\n" + PROTOTYPE_NOTE,
        {
            {"account", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Account id: SHA256(algorithm byte, key length, key bytes), 64 hex characters"},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "account", "Account id"},
                {RPCResult::Type::NUM, "nonce", "Number of operations of the account already applied"},
                {RPCResult::Type::BOOL, "converter", "Whether the account agreed to convert at the batch's rates"},
                {RPCResult::Type::ARR, "balances", "What the account holds, ascending by currency",
                {
                    {RPCResult::Type::OBJ, "", "",
                    {
                        {RPCResult::Type::NUM, "currency", "Currency"},
                        {RPCResult::Type::NUM, "amount", "Amount, in the currency's smallest unit"},
                    }},
                }},
            }
        },
        RPCExamples{HelpExampleCli("l2getaccount", "\"<account>\"") + HelpExampleRpc("l2getaccount", "\"<account>\"")},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            o_layer2::Service& l2 = EnsureLayer2();
            const Hash256 account = ParseHash(request.params[0], "account");
            const o_layer2::AccountView view = l2.GetAccount(account);
            UniValue o(UniValue::VOBJ);
            o.pushKV("account", Hex(account));
            o.pushKV("nonce", view.nonce);
            o.pushKV("converter", view.converter);
            UniValue balances(UniValue::VARR);
            for (const auto& [currency, amount] : view.balances) {
                UniValue e(UniValue::VOBJ);
                e.pushKV("currency", static_cast<uint64_t>(currency));
                e.pushKV("amount", amount);
                balances.push_back(std::move(e));
            }
            o.pushKV("balances", std::move(balances));
            return o;
        },
    };
}

RPCHelpMan l2submit()
{
    return RPCHelpMan{
        "l2submit",
        "Hand a SIGNED operation to the node, for its next batch. The node never signs: the bytes are the operation as\n"
        "its account signed it (162 bytes, then algorithm byte, key and signature). An operation that is malformed,\n"
        "not signed by the account it names for this instance, or already known is refused here and never enters a batch.\n"
        "Whether it then applies (nonce, funds, rate) is told by l2getoperation once a batch is made.\n" + PROTOTYPE_NOTE,
        {
            {"operation", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "The signed operation, hex"},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "operation_id", "SHA256 of the bytes submitted"},
                {RPCResult::Type::STR, "state", "\"queued\""},
            }
        },
        RPCExamples{HelpExampleCli("l2submit", "\"<hex>\"") + HelpExampleRpc("l2submit", "\"<hex>\"")},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            o_layer2::Service& l2 = EnsureLayer2();
            const std::vector<unsigned char> bytes = ParseHexV(request.params[0], "operation");
            Hash256 id{};
            switch (l2.Submit(bytes, id)) {
            case o_layer2::SubmitError::NONE: break;
            case o_layer2::SubmitError::MALFORMED: throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "Not the byte form of a Layer 2 operation");
            case o_layer2::SubmitError::BAD_SIGNATURE: throw JSONRPCError(RPC_VERIFY_REJECTED, "Not signed by the account it names, for this instance");
            case o_layer2::SubmitError::ALREADY_KNOWN: throw JSONRPCError(RPC_VERIFY_ALREADY_IN_UTXO_SET, "Operation already known (queued or applied)");
            case o_layer2::SubmitError::QUEUE_FULL: throw JSONRPCError(RPC_MISC_ERROR, "The queue is full");
            }
            UniValue o(UniValue::VOBJ);
            o.pushKV("operation_id", Hex(id));
            o.pushKV("state", "queued");
            return o;
        },
    };
}

RPCHelpMan l2getoperation()
{
    return RPCHelpMan{
        "l2getoperation",
        "What became of a submitted operation.\n" + PROTOTYPE_NOTE,
        {
            {"operation_id", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "The id l2submit returned"},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_HEX, "operation_id", "The id asked for"},
                {RPCResult::Type::STR, "state", "\"unknown\", \"queued\", \"applied\" (in a batch, it moved what it says) or \"failed\" (in a batch, nothing moved)"},
                {RPCResult::Type::NUM, "batch", "Number of the batch that holds it (0 when unknown or queued)"},
                {RPCResult::Type::NUM, "position", "Its position in that batch"},
                {RPCResult::Type::STR, "status", "For an operation in a batch: \"ok\" or the reason it failed; empty otherwise"},
            }
        },
        RPCExamples{HelpExampleCli("l2getoperation", "\"<operation_id>\"") + HelpExampleRpc("l2getoperation", "\"<operation_id>\"")},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            o_layer2::Service& l2 = EnsureLayer2();
            const Hash256 id = ParseHash(request.params[0], "operation_id");
            const o_layer2::OpInfo info = l2.GetOp(id);
            const bool in_batch = info.state == o_layer2::OpState::APPLIED || info.state == o_layer2::OpState::FAILED;
            UniValue o(UniValue::VOBJ);
            o.pushKV("operation_id", Hex(id));
            o.pushKV("state", info.state == o_layer2::OpState::QUEUED ? "queued" : info.state == o_layer2::OpState::APPLIED ? "applied" : info.state == o_layer2::OpState::FAILED ? "failed" : "unknown");
            o.pushKV("batch", info.batch);
            o.pushKV("position", static_cast<uint64_t>(info.position));
            o.pushKV("status", in_batch ? StatusName(info.status) : "");
            return o;
        },
    };
}

RPCHelpMan l2makebatch()
{
    return RPCHelpMan{
        "l2makebatch",
        "TEST COMMAND. The node's single batch maker turns the queue, in arrival order, into the next batch and applies it.\n"
        "When a batch is made outside a test (a clock, a Layer 1 block) is not decided.\n" + PROTOTYPE_NOTE,
        {},
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::BOOL, "made", "False when the queue was empty: no batch is made then"},
                {RPCResult::Type::NUM, "batch", "Number of the batch made (0 when none)"},
                {RPCResult::Type::NUM, "operations", "Operations in the batch"},
                {RPCResult::Type::NUM, "applied", "Operations of the batch whose status is ok"},
                {RPCResult::Type::STR_HEX, "root", "Root of the state now"},
            }
        },
        RPCExamples{HelpExampleCli("l2makebatch", "") + HelpExampleRpc("l2makebatch", "")},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            o_layer2::Service& l2 = EnsureLayer2();
            const o_layer2::MadeBatch made = l2.MakeBatch();
            if (!made.made && !made.error.empty()) throw JSONRPCError(RPC_MISC_ERROR, made.error);
            UniValue o(UniValue::VOBJ);
            o.pushKV("made", made.made);
            o.pushKV("batch", made.number);
            o.pushKV("operations", static_cast<uint64_t>(made.operations));
            o.pushKV("applied", static_cast<uint64_t>(made.applied));
            o.pushKV("root", Hex(made.made ? made.root : l2.Root()));
            return o;
        },
    };
}

RPCHelpMan l2setrates()
{
    return RPCHelpMan{
        "l2setrates",
        "TEST COMMAND. Give the rate table the following batches carry: for each currency, the value of one smallest unit\n"
        "in a common reference, as num / den. A stand-in for the Layer 1 reference rates, whose place is not decided.\n" + PROTOTYPE_NOTE,
        {
            {"rates", RPCArg::Type::ARR, RPCArg::Optional::NO, "The table, strictly ascending by currency",
            {
                {"", RPCArg::Type::OBJ, RPCArg::Optional::OMITTED, "",
                {
                    {"currency", RPCArg::Type::NUM, RPCArg::Optional::NO, "Currency"},
                    {"num", RPCArg::Type::NUM, RPCArg::Optional::NO, "Numerator, 1 to 4294967295"},
                    {"den", RPCArg::Type::NUM, RPCArg::Optional::NO, "Denominator, 1 to 4294967295"},
                }},
            }},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::NUM, "rates", "Number of currencies in the table"},
            }
        },
        RPCExamples{HelpExampleCli("l2setrates", "'[{\"currency\":1,\"num\":100,\"den\":1},{\"currency\":2,\"num\":110,\"den\":1}]'")},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            o_layer2::Service& l2 = EnsureLayer2();
            std::vector<o_layer2::Rate> rates;
            const UniValue& arr = request.params[0].get_array();
            for (size_t i = 0; i < arr.size(); ++i) {
                const UniValue& e = arr[i].get_obj();
                o_layer2::Rate r;
                r.currency = e.find_value("currency").getInt<uint32_t>();
                r.num = e.find_value("num").getInt<uint32_t>();
                r.den = e.find_value("den").getInt<uint32_t>();
                rates.push_back(r);
            }
            if (!l2.SetRates(rates)) throw JSONRPCError(RPC_INVALID_PARAMETER, "The table must be strictly ascending by currency, with num and den not zero");
            UniValue o(UniValue::VOBJ);
            o.pushKV("rates", static_cast<uint64_t>(rates.size()));
            return o;
        },
    };
}

RPCHelpMan l2createpaymentrequest()
{
    return RPCHelpMan{
        "l2createpaymentrequest",
        "For a merchant: note that `payee` expects `amount` of `currency`. The id returned is what the payer puts in the\n"
        "reference field of the payment (a payment in the same currency, or one with a conversion that delivers it).\n"
        "The request is paid by the first applied payment to the payee under this id that delivers at least the amount.\n" + PROTOTYPE_NOTE,
        {
            {"payee", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Account to be paid, 64 hex characters"},
            {"currency", RPCArg::Type::NUM, RPCArg::Optional::NO, "Currency to be received"},
            {"amount", RPCArg::Type::NUM, RPCArg::Optional::NO, "Amount to be received, in the currency's smallest unit"},
            {"reference", RPCArg::Type::STR, RPCArg::Default{""}, "The merchant's own reference (an order number), at most 64 bytes"},
        },
        RPCResult{RPCResult::Type::OBJ, "", "", RequestResultDoc()},
        RPCExamples{HelpExampleCli("l2createpaymentrequest", "\"<payee>\" 2 909 \"order 17\"")},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            o_layer2::Service& l2 = EnsureLayer2();
            const Hash256 payee = ParseHash(request.params[0], "payee");
            const uint32_t currency = request.params[1].getInt<uint32_t>();
            const int64_t amount = request.params[2].getInt<int64_t>();
            const std::string reference = request.params[3].isNull() ? "" : request.params[3].get_str();
            if (amount <= 0) throw JSONRPCError(RPC_INVALID_PARAMETER, "amount must be positive");
            if (reference.size() > o_layer2::Service::MAX_REFERENCE_SIZE) throw JSONRPCError(RPC_INVALID_PARAMETER, "reference is longer than 64 bytes");
            o_layer2::PaymentRequest created;
            if (!l2.CreateRequest(payee, currency, amount, reference, created)) throw JSONRPCError(RPC_MISC_ERROR, "The request could not be stored");
            return RequestToJson(created);
        },
    };
}

RPCHelpMan l2getpaymentrequest()
{
    return RPCHelpMan{
        "l2getpaymentrequest",
        "For a merchant: whether a payment request was paid, by which payment, in which batch.\n" + PROTOTYPE_NOTE,
        {
            {"request_id", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "The id l2createpaymentrequest returned"},
        },
        RPCResult{RPCResult::Type::OBJ, "", "", RequestResultDoc()},
        RPCExamples{HelpExampleCli("l2getpaymentrequest", "\"<request_id>\"") + HelpExampleRpc("l2getpaymentrequest", "\"<request_id>\"")},
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            o_layer2::Service& l2 = EnsureLayer2();
            o_layer2::PaymentRequest found;
            if (!l2.GetRequest(ParseHash(request.params[0], "request_id"), found)) throw JSONRPCError(RPC_INVALID_PARAMETER, "No payment request has this id");
            return RequestToJson(found);
        },
    };
}

} // namespace

bool StartOLayer2Prototype(const uint256& genesis_hash, const std::string& log_path, std::string& error)
{
    static const unsigned char MAGIC[4] = {'O', 'L', '2', 'I'};
    Hash256 instance;
    CSHA256().Write(MAGIC, 4).Write(genesis_hash.begin(), genesis_hash.size()).Finalize(instance.data());
    auto service = std::make_unique<o_layer2::Service>(instance, log_path);
    if (!service->Load(error)) return false;
    g_o_layer2 = std::move(service);
    return true;
}

void StopOLayer2Prototype() { g_o_layer2.reset(); }

void RegisterOLayer2RPCCommands(CRPCTable& t)
{
    static const CRPCCommand commands[]{
        {"olayer2", &l2getstate},
        {"olayer2", &l2getaccount},
        {"olayer2", &l2submit},
        {"olayer2", &l2getoperation},
        {"olayer2", &l2makebatch},
        {"olayer2", &l2setrates},
        {"olayer2", &l2createpaymentrequest},
        {"olayer2", &l2getpaymentrequest},
    };
    for (const auto& c : commands) {
        t.appendCommand(c.name, &c);
    }
}
