// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <consensus/o_coinbase_pay.h>

#include <consensus/o_coinbase_mint.h>

#include <array>

namespace OConsensus {

namespace {
const std::array<unsigned char, 4> PAY_TAG{'O', 'P', 'A', 'Y'};
constexpr size_t MAX_CURRENCY_CODE_LENGTH{8};

bool StartsLikeMarker(const CScript& script)
{
    return script.size() >= 6 && script[0] == OP_RETURN && script[1] == PAY_TAG.size() &&
           script[2] == PAY_TAG[0] && script[3] == PAY_TAG[1] && script[4] == PAY_TAG[2] && script[5] == PAY_TAG[3];
}
} // namespace

CScript PayMarkerScript(const std::string& currency, uint32_t count)
{
    const std::vector<unsigned char> count_bytes{
        static_cast<unsigned char>(count & 0xff), static_cast<unsigned char>((count >> 8) & 0xff),
        static_cast<unsigned char>((count >> 16) & 0xff), static_cast<unsigned char>((count >> 24) & 0xff)};
    return CScript() << OP_RETURN
                     << std::vector<unsigned char>(PAY_TAG.begin(), PAY_TAG.end())
                     << std::vector<unsigned char>(currency.begin(), currency.end())
                     << count_bytes;
}

PayMarkerKind ReadPayMarker(const CScript& script, std::string& currency, uint32_t& count)
{
    if (!StartsLikeMarker(script)) return PayMarkerKind::NOT_A_MARKER;
    CScript::const_iterator it{script.begin()};
    opcodetype opcode;
    std::vector<unsigned char> tag, code, number;
    if (!script.GetOp(it, opcode) || opcode != OP_RETURN) return PayMarkerKind::MALFORMED;
    if (!script.GetOp(it, opcode, tag) || opcode != PAY_TAG.size()) return PayMarkerKind::MALFORMED;
    if (!script.GetOp(it, opcode, code) || opcode != code.size() || code.empty() || code.size() > MAX_CURRENCY_CODE_LENGTH) return PayMarkerKind::MALFORMED;
    if (!script.GetOp(it, opcode, number) || opcode != 4 || number.size() != 4) return PayMarkerKind::MALFORMED;
    if (it != script.end()) return PayMarkerKind::MALFORMED;
    for (const unsigned char c : code) {
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return PayMarkerKind::MALFORMED;
    }
    currency.assign(code.begin(), code.end());
    count = static_cast<uint32_t>(number[0]) | (static_cast<uint32_t>(number[1]) << 8) |
            (static_cast<uint32_t>(number[2]) << 16) | (static_cast<uint32_t>(number[3]) << 24);
    if (PayMarkerScript(currency, count) != script) return PayMarkerKind::MALFORMED;
    return PayMarkerKind::MARKER;
}

CoinbasePay ReadCoinbasePay(const std::vector<CTxOut>& vout)
{
    CoinbasePay pay;
    pay.is_pay.assign(vout.size(), false);
    const auto malformed{[&pay] {
        pay.well_formed = false;
        return pay;
    }};
    bool run_closed{false}; // a run was read and an ordinary output followed it
    size_t payments{0};
    size_t i{0};
    while (i < vout.size()) {
        std::string currency;
        uint32_t count{0};
        const PayMarkerKind kind{ReadPayMarker(vout[i].scriptPubKey, currency, count)};
        if (kind == PayMarkerKind::NOT_A_MARKER) {
            if (!pay.outputs.empty()) run_closed = true;
            ++i;
            continue;
        }
        if (kind == PayMarkerKind::MALFORMED ||
            run_closed ||                                      // one run only
            vout[i].nValue != 0 ||
            count == 0 || count > static_cast<uint32_t>(PAY_OUTPUTS_PER_BLOCK) ||
            count > vout.size() - i - 1 ||                     // the payments announced are there
            payments + count > static_cast<size_t>(PAY_OUTPUTS_PER_BLOCK) ||
            pay.groups.size() >= static_cast<size_t>(PAY_GROUPS_PER_BLOCK)) {
            return malformed();
        }
        // One group per currency, the currencies in the order of their codes.
        if (!pay.groups.empty() && !(pay.groups.back().first < currency)) return malformed();
        pay.outputs.push_back(vout[i]);
        pay.is_pay[i] = true;
        for (size_t j = i + 1; j <= i + count; ++j) {
            std::string ignored_currency;
            uint32_t ignored_count{0};
            if (vout[j].nValue <= 0 || !MoneyRange(vout[j].nValue) || !MoneyRange(pay.total + vout[j].nValue) ||
                ReadPayMarker(vout[j].scriptPubKey, ignored_currency, ignored_count) != PayMarkerKind::NOT_A_MARKER ||
                ReadMintMarker(vout[j].scriptPubKey, ignored_currency, ignored_count) != MintMarkerKind::NOT_A_MARKER) {
                return malformed();
            }
            pay.total += vout[j].nValue;
            pay.outputs.push_back(vout[j]);
            pay.is_pay[j] = true;
        }
        payments += count;
        pay.groups.emplace_back(currency, count);
        i += static_cast<size_t>(count) + 1;
    }
    return pay;
}

std::vector<CTxOut> BuildPayOutputs(const std::vector<std::pair<std::string, std::vector<CTxOut>>>& payments_by_currency)
{
    std::vector<CTxOut> outputs;
    for (const auto& [currency, payments] : payments_by_currency) {
        if (payments.empty()) continue;
        outputs.emplace_back(0, PayMarkerScript(currency, static_cast<uint32_t>(payments.size())));
        outputs.insert(outputs.end(), payments.begin(), payments.end());
    }
    return outputs;
}

} // namespace OConsensus
