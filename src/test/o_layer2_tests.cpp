// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// O Layer 2 prototype: the payment state (o_layer2/payment_state.h) and the signatures of its operations
// (o_layer2/op_auth.h). No node, no chain, no fixture: the executor is plain logic over bytes. A case that signs
// holds an ECC_Context of its own.

#include <o_layer2/op_auth.h>
#include <o_layer2/payment_state.h>
#include <o_layer2/service.h>

#include <crypto/sha256.h>
#include <key.h>
#include <pubkey.h>
#include <uint256.h>

#include <boost/test/unit_test.hpp>

#include <cstddef>
#include <ctime>
#include <fstream>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <vector>

using namespace o_layer2;

namespace {

// Test numbers only, not the ids of the currency registry.
constexpr CurrencyId USD = 1, EUR = 2, JPY = 3;

// Value of one smallest unit in the common reference: USD 100, EUR 110, JPY 2/3.
std::vector<Rate> TestRates() { return {{USD, 100, 1}, {EUR, 110, 1}, {JPY, 2, 3}}; }

// Test keys: fixed secrets, so every run signs the same bytes (CKey::Sign is deterministic).
struct TestAccount {
    CKey key;
    std::vector<uint8_t> pub;
    AccountId id{};
};

std::map<AccountId, uint8_t>& KnownAccounts()
{
    static std::map<AccountId, uint8_t> known;
    return known;
}

const TestAccount& Who(uint8_t n)
{
    static std::map<uint8_t, TestAccount> all;
    auto it = all.find(n);
    if (it == all.end()) {
        TestAccount a;
        std::vector<uint8_t> secret(32, 0);
        secret[0] = 0x4c;
        secret[31] = n;
        a.key.Set(secret.begin(), secret.end(), /*fCompressedIn=*/true);
        const CPubKey pub = a.key.GetPubKey();
        a.pub.assign(pub.begin(), pub.end());
        a.id = AccountOfKey(KEY_ALG_SECP256K1, a.pub);
        KnownAccounts()[a.id] = n;
        it = all.emplace(n, std::move(a)).first;
    }
    return it->second;
}

AccountId Acct(uint8_t n) { return Who(n).id; }

Hash256 Instance(uint8_t n)
{
    Hash256 h{};
    h[0] = n;
    h[31] = 0x1E;
    return h;
}
const Hash256 INSTANCE = Instance(1);

uint256 AsUint256(const Hash256& h) { return uint256{std::span<const unsigned char>{h.data(), h.size()}}; }

// The operation signed by test account `signer`, for `instance`.
void Sign(Op& op, uint8_t signer, const Hash256& instance)
{
    const TestAccount& a = Who(signer);
    op.auth.alg = KEY_ALG_SECP256K1;
    op.auth.key = a.pub;
    op.auth.sig.clear();
    const bool ok = a.key.Sign(AsUint256(OpSigningHash(instance, op)), op.auth.sig);
    BOOST_REQUIRE(ok);
}

// The same signature with S replaced by N - S: still a signature of the same hash by the same key, in other bytes.
std::vector<uint8_t> HighS(const std::vector<uint8_t>& der)
{
    static const uint8_t N[32] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE,
                                  0xBA, 0xAE, 0xDC, 0xE6, 0xAF, 0x48, 0xA0, 0x3B, 0xBF, 0xD2, 0x5E, 0x8C, 0xD0, 0x36, 0x41, 0x41};
    const size_t len_r = der[3];
    const size_t len_s = der[5 + len_r];
    uint8_t s[32] = {0};
    for (size_t i = 0; i < len_s; ++i) s[32 - len_s + i] = der[6 + len_r + i];
    uint8_t high[32];
    int borrow = 0;
    for (int i = 31; i >= 0; --i) {
        int d = N[i] - s[i] - borrow;
        borrow = d < 0 ? 1 : 0;
        high[i] = static_cast<uint8_t>(d + 256 * borrow);
    }
    std::vector<uint8_t> out(der.begin(), der.begin() + static_cast<std::ptrdiff_t>(4 + len_r));
    out.push_back(0x02);
    out.push_back((high[0] & 0x80) ? 33 : 32);
    if (high[0] & 0x80) out.push_back(0x00);
    out.insert(out.end(), high, high + 32);
    out[1] = static_cast<uint8_t>(out.size() - 2);
    return out;
}

std::string Hex(const Hash256& h)
{
    static const char* digits = "0123456789abcdef";
    std::string s;
    for (uint8_t b : h) {
        s.push_back(digits[b >> 4]);
        s.push_back(digits[b & 15]);
    }
    return s;
}

Op Deposit(const AccountId& a, CurrencyId c, Amount amount, uint64_t nonce)
{
    Op op;
    op.type = OpType::DEPOSIT;
    op.from = a;
    op.currency = c;
    op.amount = amount;
    op.nonce = nonce;
    return op;
}

Op Withdraw(const AccountId& a, CurrencyId c, Amount amount, uint64_t nonce)
{
    Op op = Deposit(a, c, amount, nonce);
    op.type = OpType::WITHDRAW;
    return op;
}

Op Pay(const AccountId& from, const AccountId& to, CurrencyId c, Amount amount, uint64_t nonce)
{
    Op op = Withdraw(from, c, amount, nonce);
    op.type = OpType::PAY;
    op.to = to;
    return op;
}

Op PayConvert(const AccountId& from, const AccountId& to, const AccountId& converter, CurrencyId c, Amount amount, CurrencyId recv_c, Amount recv_amount, uint64_t nonce)
{
    Op op = Pay(from, to, c, amount, nonce);
    op.type = OpType::PAY_CONVERT;
    op.converter = converter;
    op.recv_currency = recv_c;
    op.recv_amount = recv_amount;
    return op;
}

Op SetConverter(const AccountId& a, uint8_t flag, uint64_t nonce)
{
    Op op;
    op.type = OpType::SET_CONVERTER;
    op.from = a;
    op.flag = flag;
    op.nonce = nonce;
    return op;
}

// The next batch for this state. An operation that comes without a signature is signed by the account it names.
std::vector<uint8_t> NextBatch(const PaymentState& s, const std::vector<Op>& ops)
{
    Batch b;
    b.number = s.BatchCount() + 1;
    b.prev_root = s.Root();
    b.rates = TestRates();
    b.ops = ops;
    for (Op& op : b.ops) {
        if (op.auth.sig.empty()) Sign(op, KnownAccounts().at(op.from), s.InstanceId());
    }
    return SerializeBatch(b);
}

struct Lcg {
    uint64_t s;
    uint32_t Next()
    {
        s = s * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<uint32_t>(s >> 33);
    }
    uint32_t Below(uint32_t n) { return Next() % n; }
};

struct RunTotals {
    std::map<OpType, int> ok;
    std::map<OpStatus, int> statuses;
    std::map<CurrencyId, Amount> supply; //!< deposits minus withdrawals of the operations that were applied
};

// A run of mixed batches, many operations wrong on purpose. Applies each batch to `s` and returns the bytes.
std::vector<std::vector<uint8_t>> BuildRun(PaymentState& s, uint64_t seed, int n_batches, int n_ops, RunTotals& totals, bool& all_conserved)
{
    Lcg rng{seed};
    const CurrencyId currencies[3] = {USD, EUR, JPY};
    const std::vector<Rate> rates = TestRates();
    std::vector<std::vector<uint8_t>> out;
    all_conserved = true;

    for (int b = 0; b < n_batches; ++b) {
        std::vector<Op> ops;
        std::map<AccountId, uint64_t> used; // operations of the account earlier in this batch
        auto nonce = [&](const AccountId& a) { return s.Nonce(a) + used[a]++; };
        if (b == 0) {
            // accounts 1 and 2 convert, everybody starts with some of each currency
            ops.push_back(SetConverter(Acct(1), 1, nonce(Acct(1))));
            ops.push_back(SetConverter(Acct(2), 1, nonce(Acct(2))));
            for (uint8_t a = 1; a <= 6; ++a) {
                for (CurrencyId c : currencies) ops.push_back(Deposit(Acct(a), c, 1000000, nonce(Acct(a))));
            }
        }
        for (int i = 0; i < n_ops; ++i) {
            const AccountId from = Acct(static_cast<uint8_t>(1 + rng.Below(6)));
            const AccountId to = Acct(static_cast<uint8_t>(1 + rng.Below(7))); // 7 = an account that starts empty
            const CurrencyId c = currencies[rng.Below(3)];
            const Amount amount = static_cast<Amount>(rng.Below(40) == 0 ? 0 : rng.Below(30) == 0 ? 50000000 : 1 + rng.Below(5000));
            const uint32_t kind = rng.Below(20);
            if (kind == 0) {
                ops.push_back(Deposit(from, c, amount, nonce(from)));
            } else if (kind == 1) {
                ops.push_back(Withdraw(from, c, amount, nonce(from)));
            } else if (kind == 2) {
                ops.push_back(SetConverter(from, static_cast<uint8_t>(rng.Below(4) != 0), nonce(from)));
            } else if (kind < 11) {
                ops.push_back(Pay(from, to, c, amount, nonce(from)));
            } else {
                const CurrencyId recv_c = currencies[rng.Below(3)];
                const AccountId converter = Acct(static_cast<uint8_t>(1 + rng.Below(3)));
                Amount recv = 0;
                if (c != recv_c) ConvertFloor(amount, rates[c - 1], rates[recv_c - 1], recv);
                if (rng.Below(15) == 0) ++recv;                      // the payer asks for one unit more than the rate gives
                else if (rng.Below(3) == 0) recv -= recv / 50;       // the payer accepts up to 2 % less
                ops.push_back(PayConvert(from, to, converter, c, amount, recv_c, recv, nonce(from)));
            }
            if (rng.Below(25) == 0) ops.back().nonce += 1; // a wrong nonce
        }

        const std::vector<uint8_t> bytes = NextBatch(s, ops);
        const BatchResult r = s.ApplyBatch(bytes);
        if (r.error != BatchError::NONE || r.statuses.size() != ops.size()) all_conserved = false;
        for (size_t i = 0; i < r.statuses.size(); ++i) {
            ++totals.statuses[r.statuses[i]];
            if (r.statuses[i] != OpStatus::OK) continue;
            ++totals.ok[ops[i].type];
            if (ops[i].type == OpType::DEPOSIT) totals.supply[ops[i].currency] += ops[i].amount;
            if (ops[i].type == OpType::WITHDRAW) totals.supply[ops[i].currency] -= ops[i].amount;
        }
        if (!s.CheckConservation()) all_conserved = false;
        for (CurrencyId c : currencies) {
            if (s.Supply(c) != totals.supply[c]) all_conserved = false;
        }
        out.push_back(bytes);
    }
    return out;
}

} // namespace

BOOST_AUTO_TEST_SUITE(o_layer2_tests)

BOOST_AUTO_TEST_CASE(muldiv_floor)
{
    uint64_t q = 99;
    BOOST_CHECK(MulDivFloor(0, 5, 3, q) && q == 0);
    BOOST_CHECK(MulDivFloor(10, 10, 3, q) && q == 33);
    BOOST_CHECK(MulDivFloor(UINT64_MAX, UINT64_MAX, UINT64_MAX, q) && q == UINT64_MAX);
    BOOST_CHECK(MulDivFloor(1ULL << 63, 4, 8, q) && q == (1ULL << 62));
    BOOST_CHECK(MulDivFloor(UINT64_MAX, 3, 4, q) && q == 13835058055282163711ULL);
    BOOST_CHECK(!MulDivFloor(UINT64_MAX, 2, 1, q)); // does not fit
    BOOST_CHECK(!MulDivFloor(1, 1, 0, q));

#ifdef __SIZEOF_INT128__
    // against the compiler's own 128-bit integers, where there are some
    Lcg rng{20261119};
    int compared = 0, wrong = 0;
    for (int i = 0; i < 20000; ++i) {
        const uint64_t a = (static_cast<uint64_t>(rng.Next()) << 32 | rng.Next()) >> rng.Below(64);
        const uint64_t b = (static_cast<uint64_t>(rng.Next()) << 32 | rng.Next()) >> rng.Below(64);
        const uint64_t d = (static_cast<uint64_t>(rng.Next()) << 32 | rng.Next()) >> rng.Below(64);
        if (d == 0) continue;
        const unsigned __int128 exact = static_cast<unsigned __int128>(a) * b / d;
        const bool fits = exact <= UINT64_MAX;
        uint64_t got = 0;
        const bool ok = MulDivFloor(a, b, d, got);
        ++compared;
        if (ok != fits || (ok && got != static_cast<uint64_t>(exact))) ++wrong;
    }
    BOOST_CHECK(compared > 19000);
    BOOST_CHECK_EQUAL(wrong, 0);
#endif

    const std::vector<Rate> rates = TestRates();
    Amount out = 0;
    BOOST_CHECK(ConvertFloor(1000, rates[0], rates[1], out) && out == 909);    // USD -> EUR, 909.09 down
    BOOST_CHECK(ConvertFloor(1000, rates[0], rates[2], out) && out == 150000); // USD -> JPY
    BOOST_CHECK(ConvertFloor(1000, rates[2], rates[0], out) && out == 6);      // JPY -> USD, 6.67 down
    BOOST_CHECK(ConvertFloor(1, rates[2], rates[0], out) && out == 0);         // less than one unit
    BOOST_CHECK(!ConvertFloor(0, rates[0], rates[1], out));
    BOOST_CHECK(!ConvertFloor(INT64_MAX, rates[0], rates[2], out)); // would pass the largest amount
}

BOOST_AUTO_TEST_CASE(batch_has_one_byte_form)
{
    Batch b;
    b.number = 7;
    b.prev_root[5] = 0x44;
    b.rates = TestRates();
    const ECC_Context ecc;
    b.ops = {Deposit(Acct(1), USD, 500, 0), Pay(Acct(1), Acct(2), USD, 120, 1), PayConvert(Acct(1), Acct(2), Acct(3), USD, 100, EUR, 90, 2),
             Withdraw(Acct(2), USD, 20, 0), SetConverter(Acct(3), 1, 0)};
    size_t auth_bytes = 0;
    for (Op& op : b.ops) {
        Sign(op, KnownAccounts().at(op.from), INSTANCE);
        BOOST_CHECK(IsAuthWellFormed(op.auth) && VerifyAuth(op.auth, OpSigningHash(INSTANCE, op)));
        auth_bytes += 1 + 2 + 33 + 2 + op.auth.sig.size();
    }
    const std::vector<uint8_t> bytes = SerializeBatch(b);
    BOOST_CHECK_EQUAL(bytes.size(), 49U + 3 * 12 + 4 + 5 * 162 + auth_bytes);
    BOOST_CHECK_EQUAL(SerializeOpBody(b.ops[2]).size(), 162U);

    // one operation alone has the same byte form as in a batch
    Op alone;
    BOOST_REQUIRE(ParseOp(SerializeOp(b.ops[2]), alone));
    BOOST_CHECK(SerializeOp(alone) == SerializeOp(b.ops[2]) && alone.recv_amount == 90);
    std::vector<uint8_t> one = SerializeOp(b.ops[2]);
    one.push_back(0);
    BOOST_CHECK(!ParseOp(one, alone));
    one.resize(100);
    BOOST_CHECK(!ParseOp(one, alone));

    Batch parsed;
    BOOST_REQUIRE(ParseBatch(bytes, parsed));
    BOOST_CHECK(SerializeBatch(parsed) == bytes);
    BOOST_CHECK(parsed.number == 7 && parsed.ops.size() == 5 && parsed.ops[2].recv_amount == 90 && parsed.rates[2].den == 3);
    BOOST_CHECK(parsed.ops[1].auth.key == Who(1).pub && parsed.ops[1].auth.sig == b.ops[1].auth.sig);

    auto refused = [](std::vector<uint8_t> v) {
        Batch x;
        return !ParseBatch(v, x);
    };
    std::vector<uint8_t> v = bytes;
    v.pop_back();
    BOOST_CHECK(refused(v)); // one byte short
    v = bytes;
    v.push_back(0);
    BOOST_CHECK(refused(v)); // one byte after the end
    v = bytes;
    v[0] = 'X';
    BOOST_CHECK(refused(v)); // not a batch
    v = bytes;
    v[4] = 1;
    BOOST_CHECK(refused(v)); // the version of the first part (no signatures)
    v[4] = 2;
    BOOST_CHECK(refused(v)); // signatures, no reference
    v[4] = 4;
    BOOST_CHECK(refused(v)); // a version not written yet
    BOOST_CHECK(refused({}));

    Batch c = b;
    std::swap(c.rates[0], c.rates[1]);
    BOOST_CHECK(refused(SerializeBatch(c))); // rates not in order
    c = b;
    c.rates[1].currency = USD;
    BOOST_CHECK(refused(SerializeBatch(c))); // a currency twice
    c = b;
    c.rates[1].den = 0;
    BOOST_CHECK(refused(SerializeBatch(c)));
    c = b;
    c.ops[1].flag = 1;
    BOOST_CHECK(refused(SerializeBatch(c))); // a field PAY does not use
    c = b;
    c.ops[0].to = Acct(2);
    BOOST_CHECK(refused(SerializeBatch(c))); // a field DEPOSIT does not use
    c = b;
    c.ops[3].reference[0] = 1;
    BOOST_CHECK(refused(SerializeBatch(c))); // a reference on a withdrawal
    c = b;
    c.ops[1].reference[0] = 1;
    BOOST_CHECK(!refused(SerializeBatch(c))); // a payment may carry one (the parser does not check signatures)
    c = b;
    c.ops[4].flag = 2;
    BOOST_CHECK(refused(SerializeBatch(c)));
    c = b;
    c.ops[3].type = static_cast<OpType>(9);
    BOOST_CHECK(refused(SerializeBatch(c))); // unknown operation

    // the key and the signature have one byte form too
    c = b;
    c.ops[1].auth.sig.clear();
    BOOST_CHECK(refused(SerializeBatch(c))); // no signature
    c = b;
    c.ops[1].auth.alg = 2;
    BOOST_CHECK(refused(SerializeBatch(c))); // an algorithm this version does not know
    c = b;
    c.ops[1].auth.key.pop_back();
    BOOST_CHECK(refused(SerializeBatch(c)));
    c = b;
    c.ops[1].auth.key[0] = 0x04;
    BOOST_CHECK(refused(SerializeBatch(c))); // not the compressed form
    c = b;
    c.ops[1].auth.sig.push_back(0);
    BOOST_CHECK(refused(SerializeBatch(c))); // a byte after the signature
    BOOST_CHECK(Who(1).key.GetPubKey().Verify(AsUint256(OpSigningHash(INSTANCE, b.ops[1])), c.ops[1].auth.sig)); // which the curve code alone accepts
    c = b;
    c.ops[1].auth.sig = HighS(b.ops[1].auth.sig);
    BOOST_CHECK(c.ops[1].auth.sig != b.ops[1].auth.sig);
    BOOST_CHECK(refused(SerializeBatch(c))); // the other S of the same signature
    BOOST_CHECK(Who(1).key.GetPubKey().Verify(AsUint256(OpSigningHash(INSTANCE, b.ops[1])), c.ops[1].auth.sig)); // which the curve code alone accepts
    c = b;
    c.ops[1].auth.sig[1] += 1; // DER length byte
    BOOST_CHECK(refused(SerializeBatch(c)));
    c.ops[1].auth.sig.push_back(0); // and a byte after S that the length counts
    BOOST_CHECK(refused(SerializeBatch(c)));

    // the account id is the hash of the algorithm byte, the length and the key
    BOOST_CHECK(AccountOfKey(KEY_ALG_SECP256K1, Who(1).pub) != AccountOfKey(KEY_ALG_SECP256K1, Who(2).pub));
    BOOST_CHECK(AccountOfKey(KEY_ALG_SECP256K1, Who(1).pub) != AccountOfKey(2, Who(1).pub));
    BOOST_CHECK_EQUAL(Hex(Acct(1)), "1dbf91600a8115d2580a3f04f7d06660db01bfd8eb86ff45408eee0d047855d7");
}

BOOST_AUTO_TEST_CASE(pay_and_nonce)
{
    const ECC_Context ecc;
    PaymentState s(INSTANCE);
    const AccountId alice = Acct(1), bob = Acct(2);
    BatchResult r = s.ApplyBatch(NextBatch(s, {
        Deposit(alice, USD, 1000, 0),
        Pay(alice, bob, USD, 300, 1),
        Pay(alice, bob, USD, 300, 1),  // the same operation again
        Pay(alice, bob, USD, 800, 2),  // more than she holds
        Pay(alice, alice, USD, 10, 2), // to herself
        Pay(alice, bob, USD, 0, 2),
        Pay(alice, bob, EUR, 5, 2), // a currency she does not hold
        Pay(bob, alice, USD, 100, 0),
        Withdraw(bob, USD, 150, 1),
        Withdraw(bob, USD, 150, 2), // 50 left
    }));
    BOOST_REQUIRE(r.error == BatchError::NONE);
    const std::vector<OpStatus> expected = {OpStatus::OK, OpStatus::OK, OpStatus::BAD_NONCE, OpStatus::INSUFFICIENT_FUNDS, OpStatus::BAD_PARTIES,
                                            OpStatus::BAD_AMOUNT, OpStatus::INSUFFICIENT_FUNDS, OpStatus::OK, OpStatus::OK, OpStatus::INSUFFICIENT_FUNDS};
    BOOST_CHECK(r.statuses == expected);
    BOOST_CHECK_EQUAL(s.Balance(alice, USD), 800);
    BOOST_CHECK_EQUAL(s.Balance(bob, USD), 50);
    BOOST_CHECK_EQUAL(s.Nonce(alice), 2U);
    BOOST_CHECK_EQUAL(s.Nonce(bob), 2U);
    BOOST_CHECK_EQUAL(s.Supply(USD), 850);
    BOOST_CHECK(s.CheckConservation());
    BOOST_CHECK(r.root == s.Root());

    // the largest amount: a balance, and the supply of a currency, never pass it
    const AccountId carol = Acct(3);
    r = s.ApplyBatch(NextBatch(s, {
        Deposit(carol, JPY, INT64_MAX, 0),
        Deposit(carol, JPY, 1, 1),
        Deposit(alice, JPY, 1, 2),
    }));
    const std::vector<OpStatus> expected_big = {OpStatus::OK, OpStatus::AMOUNT_OVERFLOW, OpStatus::AMOUNT_OVERFLOW};
    BOOST_CHECK(r.statuses == expected_big);
    BOOST_CHECK(s.Balance(carol, JPY) == INT64_MAX && s.Balance(alice, JPY) == 0 && s.Supply(JPY) == INT64_MAX);
    BOOST_CHECK(s.CheckConservation());
}

BOOST_AUTO_TEST_CASE(pay_with_conversion_is_all_or_nothing)
{
    const ECC_Context ecc;
    PaymentState s(INSTANCE);
    const AccountId payer = Acct(1), merchant = Acct(2), converter = Acct(3), other = Acct(4);
    BatchResult r = s.ApplyBatch(NextBatch(s, {
        Deposit(payer, USD, 5000, 0),
        Deposit(converter, EUR, 2000, 0),
        Deposit(other, EUR, 2000, 0),
        SetConverter(converter, 1, 1),
        PayConvert(payer, merchant, converter, USD, 1000, EUR, 909, 1),
    }));
    BOOST_REQUIRE(r.error == BatchError::NONE);
    BOOST_CHECK(r.statuses.back() == OpStatus::OK);
    // the four legs
    BOOST_CHECK_EQUAL(s.Balance(payer, USD), 4000);
    BOOST_CHECK_EQUAL(s.Balance(converter, USD), 1000);
    BOOST_CHECK_EQUAL(s.Balance(converter, EUR), 1091);
    BOOST_CHECK_EQUAL(s.Balance(merchant, EUR), 909);
    BOOST_CHECK_EQUAL(s.Balance(merchant, USD), 0);
    // no unit of either currency created or destroyed
    BOOST_CHECK_EQUAL(s.Supply(USD), 5000);
    BOOST_CHECK_EQUAL(s.Supply(EUR), 4000);
    BOOST_CHECK(s.CheckConservation());

    struct Case {
        Op op;
        OpStatus expected;
    };
    const std::vector<Case> cases = {
        {PayConvert(payer, merchant, converter, USD, 1000, EUR, 910, 2), OpStatus::BELOW_WORST_RATE}, // the rate gives 909
        {PayConvert(payer, merchant, converter, JPY, 1, USD, 1, 2), OpStatus::BELOW_WORST_RATE},      // converts to less than one unit
        {PayConvert(payer, merchant, converter, USD, 1000, 9, 909, 2), OpStatus::NO_RATE},
        {PayConvert(payer, merchant, other, USD, 1000, EUR, 909, 2), OpStatus::NOT_CONVERTER}, // holds EUR, never agreed
        {PayConvert(payer, merchant, Acct(9), USD, 1000, EUR, 909, 2), OpStatus::NOT_CONVERTER},
        {PayConvert(payer, merchant, converter, USD, 4001, EUR, 3637, 2), OpStatus::INSUFFICIENT_FUNDS},
        {PayConvert(payer, merchant, converter, USD, 4000, EUR, 3636, 2), OpStatus::CONVERTER_INSUFFICIENT},
        {PayConvert(payer, merchant, converter, USD, 4000, EUR, 1, 2), OpStatus::CONVERTER_INSUFFICIENT}, // what the rate gives is tested, not the least accepted
        {PayConvert(payer, converter, converter, USD, 1000, EUR, 909, 2), OpStatus::BAD_PARTIES},
        {PayConvert(payer, merchant, converter, USD, 1000, USD, 1000, 2), OpStatus::BAD_PARTIES},
        {PayConvert(payer, merchant, converter, USD, 1000, EUR, 909, 1), OpStatus::BAD_NONCE},
        {PayConvert(payer, merchant, converter, USD, 0, EUR, 909, 2), OpStatus::BAD_AMOUNT},
        {PayConvert(payer, merchant, converter, USD, 1000, EUR, 0, 2), OpStatus::BAD_AMOUNT}, // no least amount stated
    };
    for (const Case& c : cases) {
        const BatchResult rc = s.ApplyBatch(NextBatch(s, {c.op}));
        BOOST_REQUIRE(rc.error == BatchError::NONE);
        BOOST_CHECK(rc.statuses.size() == 1 && rc.statuses[0] == c.expected);
        // nothing moved, on any leg
        BOOST_CHECK(s.Balance(payer, USD) == 4000 && s.Balance(converter, USD) == 1000 && s.Balance(converter, EUR) == 1091);
        BOOST_CHECK(s.Balance(merchant, EUR) == 909 && s.Balance(merchant, USD) == 0 && s.Balance(other, EUR) == 2000);
        BOOST_CHECK(s.Nonce(payer) == 2 && s.Nonce(converter) == 2 && s.Nonce(merchant) == 0);
        BOOST_CHECK(s.CheckConservation());
    }

    // the payer accepts as little as 900: the payee receives what the rate gives (909), not the least accepted
    r = s.ApplyBatch(NextBatch(s, {PayConvert(payer, merchant, converter, USD, 1000, EUR, 900, 2)}));
    BOOST_CHECK(r.statuses.size() == 1 && r.statuses[0] == OpStatus::OK);
    BOOST_CHECK(s.Balance(payer, USD) == 3000 && s.Balance(converter, USD) == 2000 && s.Balance(converter, EUR) == 182 && s.Balance(merchant, EUR) == 1818);
    BOOST_CHECK(s.CheckConservation());

    // a wallet converts its own money (payer = payee), then the converter stops converting
    r = s.ApplyBatch(NextBatch(s, {
        PayConvert(payer, payer, converter, USD, 110, EUR, 100, 3),
        SetConverter(converter, 0, 2),
        PayConvert(payer, merchant, converter, USD, 110, EUR, 100, 4),
    }));
    const std::vector<OpStatus> expected = {OpStatus::OK, OpStatus::OK, OpStatus::NOT_CONVERTER};
    BOOST_CHECK(r.statuses == expected);
    BOOST_CHECK(s.Balance(payer, USD) == 2890 && s.Balance(payer, EUR) == 100 && s.Balance(converter, EUR) == 82);
    BOOST_CHECK(s.CheckConservation());
}

BOOST_AUTO_TEST_CASE(conservation_over_a_mixed_run)
{
    const ECC_Context ecc;
    PaymentState s(INSTANCE);
    RunTotals totals;
    bool conserved = false;
    BuildRun(s, 7, 150, 12, totals, conserved);
    BOOST_CHECK(conserved); // after every batch: balances add up to the supply, supply = deposits - withdrawals
    // the run really went through each path
    BOOST_CHECK(totals.ok[OpType::DEPOSIT] > 18 && totals.ok[OpType::WITHDRAW] > 0 && totals.ok[OpType::SET_CONVERTER] > 2);
    BOOST_CHECK(totals.ok[OpType::PAY] > 100 && totals.ok[OpType::PAY_CONVERT] > 50);
    for (OpStatus st : {OpStatus::BAD_AMOUNT, OpStatus::BAD_NONCE, OpStatus::BAD_PARTIES, OpStatus::INSUFFICIENT_FUNDS, OpStatus::BELOW_WORST_RATE, OpStatus::NOT_CONVERTER,
                        OpStatus::CONVERTER_INSUFFICIENT}) {
        BOOST_CHECK(totals.statuses[st] > 0);
    }
}

BOOST_AUTO_TEST_CASE(replay_gives_the_same_root)
{
    // one instance builds the run, three others only get the bytes
    const ECC_Context ecc;
    PaymentState builder(INSTANCE);
    RunTotals totals;
    bool conserved = false;
    const std::vector<std::vector<uint8_t>> run = BuildRun(builder, 11, 60, 12, totals, conserved);
    BOOST_REQUIRE(conserved && run.size() == 60);

    PaymentState node[3] = {PaymentState(INSTANCE), PaymentState(INSTANCE), PaymentState(INSTANCE)};
    PaymentState check(INSTANCE);
    for (const std::vector<uint8_t>& bytes : run) {
        const BatchResult expected = check.ApplyBatch(bytes);
        BOOST_REQUIRE(expected.error == BatchError::NONE);
        for (PaymentState& n : node) {
            const BatchResult r = n.ApplyBatch(bytes);
            BOOST_CHECK(r.error == BatchError::NONE && r.root == expected.root && r.statuses == expected.statuses && r.batch_hash == expected.batch_hash);
        }
    }
    for (PaymentState& n : node) BOOST_CHECK(n.Root() == builder.Root() && n.BatchCount() == 60);

    const Hash256 empty_root = PaymentState(INSTANCE).Root();

    // a batch out of turn, or twice, is refused and changes nothing
    PaymentState late(INSTANCE);
    BOOST_CHECK(late.ApplyBatch(run[1]).error == BatchError::WRONG_NUMBER);
    BOOST_CHECK(late.Root() == empty_root);
    BOOST_CHECK(late.ApplyBatch(run[0]).error == BatchError::NONE);
    const Hash256 after_first = late.Root();
    BOOST_CHECK(late.ApplyBatch(run[0]).error == BatchError::WRONG_NUMBER);
    BOOST_CHECK(late.Root() == after_first);

    // one bit changed in the first batch (the amount of the first deposit): the batch is refused whole, on every node
    Batch first;
    BOOST_REQUIRE(ParseBatch(run[0], first));
    BOOST_REQUIRE(first.ops.size() > 2 && first.ops[2].type == OpType::DEPOSIT);
    first.ops[2].amount ^= 1;
    PaymentState fooled(INSTANCE);
    const BatchResult rf = fooled.ApplyBatch(SerializeBatch(first));
    BOOST_CHECK(rf.error == BatchError::BAD_SIGNATURE && rf.bad_op == 2 && rf.statuses.empty());
    BOOST_CHECK(fooled.Root() == empty_root && fooled.BatchCount() == 0);

    // the same bytes do not apply to another instance, even to its empty state
    PaymentState elsewhere(Instance(2));
    BOOST_CHECK(elsewhere.Root() != empty_root);
    BOOST_CHECK(elsewhere.ApplyBatch(run[0]).error == BatchError::WRONG_PREV_ROOT);

    // garbage is refused and changes nothing
    BOOST_CHECK(fooled.ApplyBatch({1, 2, 3}).error == BatchError::MALFORMED);
    BOOST_CHECK(fooled.Root() == empty_root);
}

// Who may move what: the account named in `from`, by its signature, for this instance, once.
BOOST_AUTO_TEST_CASE(signatures)
{
    const ECC_Context ecc;
    PaymentState s(INSTANCE);
    const AccountId alice = Acct(1), bob = Acct(2), mallory = Acct(5);
    BOOST_REQUIRE(s.ApplyBatch(NextBatch(s, {Deposit(alice, USD, 1000, 0), Deposit(bob, USD, 1000, 0), Deposit(mallory, USD, 10, 0)})).error == BatchError::NONE);
    const Hash256 root = s.Root();

    // each batch below is refused whole: nothing moves, the honest operation next to the bad one included
    auto refused_whole = [&](const Op& bad, uint32_t at = 1) {
        std::vector<Op> ops = {Pay(bob, alice, USD, 1, 1), Pay(bob, alice, USD, 1, 2)};
        ops.insert(ops.begin() + at, bad);
        const BatchResult r = s.ApplyBatch(NextBatch(s, ops));
        return r.error == BatchError::BAD_SIGNATURE && r.bad_op == at && r.statuses.empty() && r.root == root && s.Root() == root && s.BatchCount() == 1 &&
               s.Balance(alice, USD) == 1000 && s.Balance(bob, USD) == 1000 && s.Nonce(bob) == 1;
    };

    // forged: mallory signs a payment out of alice's account, with its own key or under alice's key
    Op op = Pay(alice, mallory, USD, 500, 1);
    Sign(op, 5, INSTANCE);
    BOOST_CHECK(refused_whole(op));
    BOOST_CHECK(refused_whole(op, 0));
    BOOST_CHECK(refused_whole(op, 2));
    op.auth.key = Who(1).pub;
    BOOST_CHECK(refused_whole(op));

    // changed after alice signed: the amount, the payee, the currency, the nonce
    const Op signed_pay = [&] {
        Op p = Pay(alice, bob, USD, 5, 1);
        Sign(p, 1, INSTANCE);
        return p;
    }();
    op = signed_pay;
    op.amount = 500;
    BOOST_CHECK(refused_whole(op));
    op = signed_pay;
    op.to = mallory;
    BOOST_CHECK(refused_whole(op));
    op = signed_pay;
    op.currency = EUR;
    BOOST_CHECK(refused_whole(op));
    op = signed_pay;
    op.nonce = 2;
    BOOST_CHECK(refused_whole(op));
    op = signed_pay;
    op.type = OpType::WITHDRAW; // the same fields read as another operation
    op.to = AccountId{};
    BOOST_CHECK(refused_whole(op));

    // what the payment is for is signed too
    op = signed_pay;
    op.reference[7] = 1;
    BOOST_CHECK(refused_whole(op));

    // a conversion: the least amount accepted and the converter are signed too
    Op conv = PayConvert(alice, bob, mallory, USD, 110, EUR, 100, 1);
    Sign(conv, 1, INSTANCE);
    op = conv;
    op.recv_amount = 1;
    BOOST_CHECK(refused_whole(op));
    op = conv;
    op.converter = bob;
    BOOST_CHECK(refused_whole(op));

    // agreeing to convert is the account's own word
    op = SetConverter(alice, 1, 1);
    Sign(op, 5, INSTANCE);
    BOOST_CHECK(refused_whole(op));
    // and so is a deposit, in this prototype
    op = Deposit(alice, USD, 7, 1);
    Sign(op, 5, INSTANCE);
    BOOST_CHECK(refused_whole(op));

    // signed by alice, for another instance
    op = Pay(alice, bob, USD, 5, 1);
    Sign(op, 1, Instance(2));
    BOOST_CHECK(refused_whole(op));

    // a key that is not a point of the curve (x = 5 has no y): well formed, never verifies
    op = signed_pay;
    op.auth.key.assign(33, 0);
    op.auth.key[0] = 0x02;
    op.auth.key[32] = 5;
    op.from = AccountOfKey(KEY_ALG_SECP256K1, op.auth.key);
    BOOST_CHECK(IsAuthWellFormed(op.auth));
    BOOST_CHECK(refused_whole(op));

    // the signed operation itself applies, once: the same bytes again, in the same batch or a later one, do nothing
    BatchResult r = s.ApplyBatch(NextBatch(s, {signed_pay, signed_pay}));
    BOOST_REQUIRE(r.error == BatchError::NONE);
    BOOST_CHECK(r.statuses[0] == OpStatus::OK && r.statuses[1] == OpStatus::BAD_NONCE);
    r = s.ApplyBatch(NextBatch(s, {signed_pay}));
    BOOST_CHECK(r.error == BatchError::NONE && r.statuses[0] == OpStatus::BAD_NONCE);
    BOOST_CHECK(s.Balance(alice, USD) == 995 && s.Balance(bob, USD) == 1005 && s.Nonce(alice) == 2);

    // a deposit is not replayed either (it uses the account's nonce since this part)
    Op dep = Deposit(mallory, USD, 10, 1);
    Sign(dep, 5, INSTANCE);
    r = s.ApplyBatch(NextBatch(s, {dep, dep}));
    BOOST_CHECK(r.statuses[0] == OpStatus::OK && r.statuses[1] == OpStatus::BAD_NONCE && s.Balance(mallory, USD) == 20 && s.Supply(USD) == 2020);

    // as it stands (no expiry): an operation that failed keeps its nonce, so the same signed bytes apply later if they then pass
    Op big = Pay(mallory, bob, USD, 100, 2);
    Sign(big, 5, INSTANCE);
    r = s.ApplyBatch(NextBatch(s, {big}));
    BOOST_CHECK(r.statuses[0] == OpStatus::INSUFFICIENT_FUNDS);
    r = s.ApplyBatch(NextBatch(s, {Pay(alice, mallory, USD, 80, 2), big}));
    BOOST_CHECK(r.statuses[0] == OpStatus::OK && r.statuses[1] == OpStatus::OK && s.Balance(mallory, USD) == 0);
    BOOST_CHECK(s.CheckConservation());
}

// The node's side of the prototype: queue, single batch maker, payment requests, log and replay (o_layer2/service.h).
BOOST_AUTO_TEST_CASE(service_queue_batches_requests_and_replay)
{
    const ECC_Context ecc;
    const std::string log = (std::filesystem::temp_directory_path() / ("o_layer2_tests_" + std::to_string(static_cast<long long>(std::time(nullptr))) + "_" + std::to_string(static_cast<long long>(std::clock())) + ".log")).string();
    std::remove(log.c_str());
    const AccountId wallet = Acct(1), merchant = Acct(2), converter = Acct(3);
    auto submit = [](Service& s, Op op, Hash256& id) {
        if (op.auth.sig.empty()) Sign(op, KnownAccounts().at(op.from), s.InstanceId());
        return s.Submit(SerializeOp(op), id);
    };
    Hash256 id{}, pay_id{}, conv_id{}, small_id{};
    Hash256 root_before_restart{};
    PaymentRequest plain, converted, unpaid;
    {
        Service s(INSTANCE, log);
        std::string error;
        BOOST_REQUIRE(s.Load(error));
        BOOST_CHECK(!s.MakeBatch().made); // nothing queued: no batch
        BOOST_CHECK(s.SetRates(TestRates()));
        BOOST_CHECK(!s.SetRates({{EUR, 1, 1}, {USD, 1, 1}}));

        BOOST_CHECK(submit(s, Deposit(wallet, USD, 5000, 0), id) == SubmitError::NONE);
        BOOST_CHECK(s.GetOp(id).state == OpState::QUEUED && s.Queued() == 1);
        BOOST_CHECK(submit(s, Deposit(wallet, USD, 5000, 0), id) == SubmitError::ALREADY_KNOWN); // the same bytes
        BOOST_CHECK(submit(s, Deposit(converter, EUR, 4000, 0), id) == SubmitError::NONE);
        BOOST_CHECK(submit(s, SetConverter(converter, 1, 1), id) == SubmitError::NONE);

        // refused at the door: never in the queue, never in a batch
        Op forged = Pay(wallet, merchant, USD, 10, 1);
        Sign(forged, 2, INSTANCE); // the merchant signs a payment out of the wallet
        BOOST_CHECK(submit(s, forged, id) == SubmitError::BAD_SIGNATURE);
        Op elsewhere = Pay(wallet, merchant, USD, 10, 1);
        Sign(elsewhere, 1, Instance(2));
        BOOST_CHECK(submit(s, elsewhere, id) == SubmitError::BAD_SIGNATURE);
        Op altered = Pay(wallet, merchant, USD, 10, 1);
        Sign(altered, 1, INSTANCE);
        altered.amount = 4000;
        BOOST_CHECK(submit(s, altered, id) == SubmitError::BAD_SIGNATURE);
        BOOST_CHECK(s.Submit({1, 2, 3}, id) == SubmitError::MALFORMED);
        BOOST_CHECK_EQUAL(s.Queued(), 3U);

        // the merchant asks for 300 USD and for 909 EUR; and for 50 USD that will be underpaid
        BOOST_REQUIRE(s.CreateRequest(merchant, USD, 300, "order 1", plain));
        BOOST_REQUIRE(s.CreateRequest(merchant, EUR, 909, "order 2", converted));
        BOOST_REQUIRE(s.CreateRequest(merchant, USD, 50, "order 3", unpaid));
        PaymentRequest twin;
        BOOST_REQUIRE(s.CreateRequest(merchant, USD, 300, "order 1", twin));
        BOOST_CHECK(twin.id != plain.id); // two equal requests, two ids
        BOOST_CHECK(!s.CreateRequest(merchant, USD, 0, "", twin));
        BOOST_CHECK(!s.CreateRequest(merchant, USD, 1, std::string(65, 'x'), twin));

        Op pay = Pay(wallet, merchant, USD, 300, 1);
        pay.reference = plain.id;
        BOOST_CHECK(submit(s, pay, pay_id) == SubmitError::NONE);
        Op conv = PayConvert(wallet, merchant, converter, USD, 1000, EUR, 900, 2); // accepts as little as 900; the rate gives 909
        conv.reference = converted.id;
        BOOST_CHECK(submit(s, conv, conv_id) == SubmitError::NONE);
        Op small = Pay(wallet, merchant, USD, 49, 3);
        small.reference = unpaid.id;
        BOOST_CHECK(submit(s, small, small_id) == SubmitError::NONE);
        // three payments that carry a request's id and must NOT pay it: to another payee, in another currency, and one that fails
        PaymentRequest other_payee, other_currency, never;
        BOOST_REQUIRE(s.CreateRequest(merchant, USD, 300, "order 5", other_payee));
        BOOST_REQUIRE(s.CreateRequest(merchant, EUR, 100, "order 6", other_currency));
        BOOST_REQUIRE(s.CreateRequest(merchant, USD, 9000, "order 7", never));
        Op wrong = Pay(wallet, converter, USD, 300, 4);
        wrong.reference = other_payee.id;
        BOOST_CHECK(submit(s, wrong, id) == SubmitError::NONE);
        wrong = Pay(wallet, merchant, USD, 300, 5);
        wrong.reference = other_currency.id;
        BOOST_CHECK(submit(s, wrong, id) == SubmitError::NONE);
        Op too_much = Pay(wallet, merchant, USD, 9000, 6);
        too_much.reference = never.id;
        Hash256 too_much_id{};
        BOOST_CHECK(submit(s, too_much, too_much_id) == SubmitError::NONE);

        const MadeBatch made = s.MakeBatch();
        BOOST_REQUIRE(made.made);
        BOOST_CHECK(made.number == 1 && made.operations == 9 && made.applied == 8 && made.root == s.Root() && s.Queued() == 0);
        BOOST_CHECK(s.GetOp(pay_id).state == OpState::APPLIED && s.GetOp(pay_id).batch == 1 && s.GetOp(pay_id).position == 3);
        BOOST_CHECK(s.GetOp(too_much_id).state == OpState::FAILED && s.GetOp(too_much_id).status == OpStatus::INSUFFICIENT_FUNDS);
        BOOST_CHECK(submit(s, pay, id) == SubmitError::ALREADY_KNOWN); // an applied operation is not taken twice

        BOOST_REQUIRE(s.GetRequest(plain.id, plain) && s.GetRequest(converted.id, converted) && s.GetRequest(unpaid.id, unpaid) && s.GetRequest(twin.id, twin));
        BOOST_CHECK(plain.paid && plain.paid_batch == 1 && plain.paid_op == pay_id && plain.payer == wallet && plain.received == 300);
        BOOST_CHECK(converted.paid && converted.paid_op == conv_id && converted.received == 909);
        BOOST_CHECK(!unpaid.paid && !twin.paid); // 49 for 50 is not a payment of the request; the twin has its own id
        BOOST_REQUIRE(s.GetRequest(other_payee.id, other_payee) && s.GetRequest(other_currency.id, other_currency) && s.GetRequest(never.id, never));
        BOOST_CHECK(!other_payee.paid && !other_currency.paid && !never.paid);

        const AccountView m = s.GetAccount(merchant);
        BOOST_CHECK(m.nonce == 0 && m.balances.size() == 2 && m.balances[0].second == 649 && m.balances[1].second == 909);

        // a failed operation may come back: once the wallet holds enough, the same bytes apply
        BOOST_CHECK(submit(s, Deposit(wallet, USD, 9000, 6), id) == SubmitError::NONE);
        Op second = Pay(wallet, merchant, USD, 300, 7); // a second payment under a request already paid
        second.reference = plain.id;
        BOOST_CHECK(submit(s, second, id) == SubmitError::NONE);
        BOOST_CHECK(s.MakeBatch().applied == 2);
        BOOST_REQUIRE(s.GetRequest(plain.id, plain));
        BOOST_CHECK(plain.paid_batch == 1 && plain.paid_op == pay_id); // the request keeps its first payment
        BOOST_CHECK(submit(s, too_much, id) == SubmitError::NONE); // state FAILED: taken again
        BOOST_CHECK(s.MakeBatch().applied == 0);                   // its nonce (6) was used by the deposit: bad_nonce
        BOOST_CHECK(s.GetOp(too_much_id).status == OpStatus::BAD_NONCE && s.BatchCount() == 3);

        // an operation still in the queue when the node stops is not kept
        BOOST_CHECK(submit(s, Pay(wallet, merchant, USD, 1, 8), id) == SubmitError::NONE);
        root_before_restart = s.Root();
    }
    {
        // a restart: the log replays to the same root, statuses and paid requests
        Service s(INSTANCE, log);
        std::string error;
        BOOST_REQUIRE(s.Load(error));
        BOOST_CHECK(s.Root() == root_before_restart && s.BatchCount() == 3 && s.Queued() == 0);
        BOOST_CHECK(s.GetOp(id).state == OpState::UNKNOWN);
        BOOST_CHECK(s.GetOp(pay_id).state == OpState::APPLIED && s.GetOp(conv_id).batch == 1);
        PaymentRequest again;
        BOOST_REQUIRE(s.GetRequest(converted.id, again));
        BOOST_CHECK(again.paid && again.paid_op == conv_id && again.received == 909 && again.reference == "order 2");
        BOOST_REQUIRE(s.GetRequest(unpaid.id, again));
        BOOST_CHECK(!again.paid);
        BOOST_CHECK(s.Rates().size() == 3); // the table of the last batch
    }
    {
        // a record cut short at the end is dropped, and the log goes on from there
        { std::ofstream f(log, std::ios::binary | std::ios::app); f.write("B\x40\x00\x00\x00half", 9); }
        Service s(INSTANCE, log);
        std::string error;
        BOOST_REQUIRE(s.Load(error));
        BOOST_CHECK(s.Root() == root_before_restart);
        BOOST_CHECK(submit(s, Pay(wallet, merchant, USD, 1, 8), id) == SubmitError::NONE);
        BOOST_REQUIRE(s.MakeBatch().made);
        root_before_restart = s.Root();
        Service t(INSTANCE, log);
        BOOST_REQUIRE(t.Load(error));
        BOOST_CHECK(t.Root() == root_before_restart && t.BatchCount() == 4);
    }
    {
        // the log of one instance does not replay on another: the service says so and serves nothing
        Service s(Instance(2), log);
        std::string error;
        BOOST_CHECK(!s.Load(error) && !error.empty());
    }
    std::remove(log.c_str());
}

// Step 3: one batch maker; followers re-run its batches and apply them only when they reach the root announced
// (o_layer2/service.h, ReceiveBatch). The test is the carrier: it hands the bytes from one Service to another.
BOOST_AUTO_TEST_CASE(followers_rerun_the_makers_batches)
{
    const ECC_Context ecc;
    const std::string flog = (std::filesystem::temp_directory_path() / ("o_layer2_net_" + std::to_string(static_cast<long long>(std::time(nullptr))) + "_" + std::to_string(static_cast<long long>(std::clock())) + ".log")).string();
    std::remove(flog.c_str());
    const AccountId wallet = Acct(1), merchant = Acct(2), converter = Acct(3);
    auto submit = [](Service& s, Op op, Hash256& id) {
        if (op.auth.sig.empty()) Sign(op, KnownAccounts().at(op.from), s.InstanceId());
        return s.Submit(SerializeOp(op), id);
    };
    Hash256 id{}, dep_id{};
    Service maker(INSTANCE, "");
    auto announce = [&](uint64_t n) {
        std::vector<uint8_t> a;
        BOOST_REQUIRE(maker.GetAnnouncement(n, a));
        return a;
    };
    auto carry_ops = [&](const Service& from) {
        for (const std::vector<uint8_t>& op : from.PendingOps()) {
            Hash256 x{};
            maker.Submit(op, x);
        }
    };
    auto same_accounts = [&](const Service& s) {
        for (const AccountId& a : {wallet, merchant, converter}) {
            if (s.GetAccount(a).balances != maker.GetAccount(a).balances || s.GetAccount(a).nonce != maker.GetAccount(a).nonce) return false;
        }
        return s.Root() == maker.Root() && s.BatchCount() == maker.BatchCount();
    };
    {
        Service f1(INSTANCE, flog, Role::FOLLOWER), f2(INSTANCE, "", Role::FOLLOWER);
        std::string error;
        BOOST_REQUIRE(f1.Load(error));
        BOOST_CHECK(maker.GetRole() == Role::MAKER && f1.GetRole() == Role::FOLLOWER);
        BOOST_CHECK(maker.Replication().role == Role::MAKER && f1.Replication().role == Role::FOLLOWER && f1.Replication().in_step);

        // a follower makes no batch and sets no rates; an operation handed to it is checked and held for the maker
        BOOST_CHECK(maker.SetRates(TestRates()));
        BOOST_CHECK(!f1.SetRates(TestRates()) && f1.Rates().empty());
        BOOST_CHECK(submit(f1, Deposit(wallet, USD, 5000, 0), dep_id) == SubmitError::NONE);
        Op forged = Pay(wallet, merchant, USD, 10, 1);
        Sign(forged, 2, INSTANCE);
        BOOST_CHECK(submit(f1, forged, id) == SubmitError::BAD_SIGNATURE); // checked at the follower's door too
        const MadeBatch not_made = f1.MakeBatch();
        BOOST_CHECK(!not_made.made && !not_made.error.empty());
        BOOST_CHECK(f1.BatchCount() == 0 && f1.Queued() == 1 && f1.PendingOps().size() == 1);
        carry_ops(f1);
        BOOST_CHECK_EQUAL(maker.Queued(), 1U);
        BOOST_CHECK(submit(maker, Deposit(converter, EUR, 4000, 0), id) == SubmitError::NONE);
        BOOST_CHECK(submit(maker, SetConverter(converter, 1, 1), id) == SubmitError::NONE);
        BOOST_REQUIRE(maker.MakeBatch().made); // batch 1

        // the maker takes no batch; nobody announces a batch it does not hold
        BOOST_CHECK(maker.ReceiveBatch(announce(1)).error == ReceiveError::NOT_FOLLOWER);
        std::vector<uint8_t> nothing;
        BOOST_CHECK(!maker.GetAnnouncement(0, nothing) && !maker.GetAnnouncement(2, nothing) && !f1.GetAnnouncement(1, nothing));

        // batch 1 reaches the follower: re-run, same root, applied; what it held for the maker leaves its queue
        ReceiveResult r = f1.ReceiveBatch(announce(1));
        BOOST_CHECK(r.error == ReceiveError::NONE && r.number == 1 && r.operations == 3 && r.applied == 3 && r.root == maker.Root());
        BOOST_CHECK(same_accounts(f1) && f1.Queued() == 0 && f1.GetOp(dep_id).state == OpState::APPLIED && f1.GetOp(dep_id).batch == 1);
        BOOST_CHECK_EQUAL(f1.Rates().size(), 3U); // the rates are the batch's
        BOOST_CHECK(f1.GetAccount(wallet).balances.size() == 1 && f1.GetAccount(wallet).balances[0].second == 5000);
        // the same batch again: already held, not a refusal
        r = f1.ReceiveBatch(announce(1));
        BOOST_CHECK(r.error == ReceiveError::ALREADY_HELD && f1.Replication().refusals == 0 && f1.Replication().in_step && f1.BatchCount() == 1);

        BOOST_CHECK(submit(maker, Pay(wallet, merchant, USD, 300, 1), id) == SubmitError::NONE);
        BOOST_REQUIRE(maker.MakeBatch().made); // batch 2
        BOOST_CHECK(submit(maker, PayConvert(wallet, merchant, converter, USD, 1000, EUR, 900, 2), id) == SubmitError::NONE);
        BOOST_REQUIRE(maker.MakeBatch().made); // batch 3

        // every refusal: the follower stays on batch 1, counts the refusal, names the reason, is out of step
        const Hash256 root1 = f1.Root();
        auto refused = [&](const std::vector<uint8_t>& bytes, ReceiveError want) {
            const uint64_t before = f1.Replication().refusals;
            const ReceiveResult x = f1.ReceiveBatch(bytes);
            const ReplicationView v = f1.Replication();
            return x.error == want && x.root == root1 && f1.Root() == root1 && f1.BatchCount() == 1 && v.refusals == before + 1 && !v.in_step && v.last_reason == want && v.last_batch == 1;
        };
        BOOST_CHECK(refused(announce(3), ReceiveError::GAP)); // batch 2 skipped
        BOOST_CHECK_EQUAL(f1.Replication().last_refused_number, 3U);

        const std::vector<uint8_t> good2 = announce(2);
        Announcement a;
        BOOST_REQUIRE(ParseAnnouncement(good2, a));
        BOOST_CHECK(SerializeAnnouncement(a) == good2 && a.number == 2 && a.instance == INSTANCE && a.prev_root == root1);
        std::vector<uint8_t> bytes = good2;
        bytes.push_back(0);
        BOOST_CHECK(refused(bytes, ReceiveError::MALFORMED));
        bytes = good2;
        bytes.pop_back();
        BOOST_CHECK(refused(bytes, ReceiveError::MALFORMED));
        bytes = good2;
        bytes[0] ^= 1;
        BOOST_CHECK(refused(bytes, ReceiveError::MALFORMED));
        bytes = good2;
        bytes[4] = 2; // another version of the announcement
        BOOST_CHECK(refused(bytes, ReceiveError::MALFORMED));
        BOOST_CHECK(refused({}, ReceiveError::MALFORMED));
        Announcement x = a;
        x.batch.push_back(0); // the announcement is well formed, its batch is not
        BOOST_CHECK(refused(SerializeAnnouncement(x), ReceiveError::MALFORMED));
        x = a;
        x.instance = Instance(2);
        BOOST_CHECK(refused(SerializeAnnouncement(x), ReceiveError::WRONG_INSTANCE));
        x = a;
        x.number = 3; // not the number written in the batch
        BOOST_CHECK(refused(SerializeAnnouncement(x), ReceiveError::INCONSISTENT));
        x = a;
        x.prev_root[0] ^= 1; // not the root written in the batch
        BOOST_CHECK(refused(SerializeAnnouncement(x), ReceiveError::INCONSISTENT));
        x = a;
        x.prev_batch_hash[0] ^= 1;
        BOOST_CHECK(refused(SerializeAnnouncement(x), ReceiveError::WRONG_PREVIOUS_BATCH));
        x = a;
        x.post_root[0] ^= 1; // a maker that announces a root the batch does not give
        BOOST_CHECK(refused(SerializeAnnouncement(x), ReceiveError::ROOT_MISMATCH));
        Batch inner;
        BOOST_REQUIRE(ParseBatch(a.batch, inner));
        {
            Batch b = inner; // built on another state, and announced so
            b.prev_root[0] ^= 1;
            x = a;
            x.batch = SerializeBatch(b);
            x.prev_root = b.prev_root;
            BOOST_CHECK(refused(SerializeAnnouncement(x), ReceiveError::WRONG_PREV_ROOT));
            b = inner; // one operation changed after its account signed it: the follower checks every signature itself
            b.ops[0].amount = 3000;
            x = a;
            x.batch = SerializeBatch(b);
            BOOST_CHECK(refused(SerializeAnnouncement(x), ReceiveError::BATCH_REFUSED));
            BOOST_CHECK(f1.Replication().last_batch_error == BatchError::BAD_SIGNATURE);
            Hash256 h{};
            CSHA256().Write(x.batch.data(), x.batch.size()).Finalize(h.data());
            BOOST_CHECK(f1.Replication().last_refused_hash == h && f1.Replication().last_refused_number == 2);
        }
        {
            // a second, different batch under a number the follower holds (another maker, same instance)
            Service other(INSTANCE, "");
            BOOST_CHECK(other.SetRates(TestRates()));
            BOOST_CHECK(submit(other, Deposit(converter, EUR, 4000, 0), id) == SubmitError::NONE);
            BOOST_REQUIRE(other.MakeBatch().made);
            std::vector<uint8_t> rival;
            BOOST_REQUIRE(other.GetAnnouncement(1, rival));
            BOOST_CHECK(refused(rival, ReceiveError::CONFLICT));
        }
        BOOST_CHECK(f1.GetAccount(merchant).balances.empty()); // nothing of all that moved anything

        // the batches as made, in order: applied, in step again; a follower that starts late ends on the same state
        r = f1.ReceiveBatch(good2);
        BOOST_CHECK(r.error == ReceiveError::NONE && f1.Replication().in_step && f1.Replication().refusals > 10);
        BOOST_CHECK(f1.ReceiveBatch(announce(3)).error == ReceiveError::NONE && same_accounts(f1));
        BOOST_CHECK(f2.ReceiveBatch(announce(2)).error == ReceiveError::GAP && f2.BatchCount() == 0);
        for (uint64_t n = 1; n <= 3; ++n) BOOST_CHECK(f2.ReceiveBatch(announce(n)).error == ReceiveError::NONE);
        BOOST_CHECK(same_accounts(f2) && f2.Replication().in_step);
        // a follower hands on what it holds: byte for byte the maker's announcement
        std::vector<uint8_t> from_follower;
        BOOST_CHECK(f2.GetAnnouncement(2, from_follower) && from_follower == good2);
    }
    {
        // the follower restarts: its log replays to the maker's state, and it goes on
        Service f1(INSTANCE, flog, Role::FOLLOWER);
        std::string error;
        BOOST_REQUIRE(f1.Load(error));
        BOOST_CHECK(same_accounts(f1) && f1.BatchCount() == 3);
        Hash256 next_id{}, later_id{};
        BOOST_CHECK(submit(f1, Pay(wallet, merchant, USD, 1, 3), next_id) == SubmitError::NONE);
        carry_ops(f1);
        BOOST_CHECK(submit(f1, Pay(wallet, merchant, USD, 2, 4), later_id) == SubmitError::NONE); // not carried yet
        BOOST_REQUIRE(maker.MakeBatch().made); // batch 4
        BOOST_CHECK(f1.ReceiveBatch(announce(4)).error == ReceiveError::NONE && same_accounts(f1));
        BOOST_CHECK(f1.GetOp(next_id).state == OpState::APPLIED && f1.GetOp(later_id).state == OpState::QUEUED && f1.Queued() == 1);
        std::vector<uint8_t> replayed;
        BOOST_CHECK(f1.GetAnnouncement(2, replayed) && replayed == announce(2));
    }
    {
        // another instance takes nothing; a follower that cannot store a good batch does not apply it and blames nobody
        Service elsewhere(Instance(2), "", Role::FOLLOWER);
        BOOST_CHECK(elsewhere.ReceiveBatch(announce(1)).error == ReceiveError::WRONG_INSTANCE && elsewhere.BatchCount() == 0);
        Service no_disk(INSTANCE, "/o_layer2_no_such_directory/follower.log", Role::FOLLOWER);
        BOOST_CHECK(no_disk.ReceiveBatch(announce(1)).error == ReceiveError::LOG_FAILED && no_disk.BatchCount() == 0 && no_disk.Replication().refusals == 0);
    }
    std::remove(flog.c_str());
}

// Fixed results: the same values must come out of every compiler, standard library and machine.
BOOST_AUTO_TEST_CASE(fixed_roots)
{
    const ECC_Context ecc;
    BOOST_CHECK_EQUAL(Hex(PaymentState(INSTANCE).Root()), "319f4585a04cac29abbdb8a7c29e47cb10870a7bb92443d19c75bfbf31840557");

    PaymentState s(INSTANCE);
    RunTotals totals;
    bool conserved = false;
    BuildRun(s, 11, 60, 12, totals, conserved);
    BOOST_CHECK(conserved);
    BOOST_CHECK_EQUAL(Hex(s.Root()), "e61648b781bc8c381ff390447b90bc03cd47fef875d04608c97d2590bf369314");
    BOOST_CHECK_EQUAL(totals.statuses[OpStatus::OK], 264);
}

BOOST_AUTO_TEST_SUITE_END()
