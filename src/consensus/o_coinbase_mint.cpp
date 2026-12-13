// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <consensus/o_coinbase_mint.h>

#include <array>

namespace OConsensus {

namespace {

const std::array<unsigned char, 4> MINT_TAG{'O', 'M', 'N', 'T'};
constexpr size_t MAX_CURRENCY_CODE_LENGTH{8};

bool StartsLikeMarker(const CScript& script)
{
    return script.size() >= 6 && script[0] == OP_RETURN && script[1] == MINT_TAG.size() &&
           script[2] == MINT_TAG[0] && script[3] == MINT_TAG[1] && script[4] == MINT_TAG[2] && script[5] == MINT_TAG[3];
}

} // namespace

CScript MintMarkerScript(const std::string& currency, uint32_t count)
{
    const std::vector<unsigned char> count_bytes{
        static_cast<unsigned char>(count & 0xff), static_cast<unsigned char>((count >> 8) & 0xff),
        static_cast<unsigned char>((count >> 16) & 0xff), static_cast<unsigned char>((count >> 24) & 0xff)};
    return CScript() << OP_RETURN
                     << std::vector<unsigned char>(MINT_TAG.begin(), MINT_TAG.end())
                     << std::vector<unsigned char>(currency.begin(), currency.end())
                     << count_bytes;
}

MintMarkerKind ReadMintMarker(const CScript& script, std::string& currency, uint32_t& count)
{
    if (!StartsLikeMarker(script)) return MintMarkerKind::NOT_A_MARKER;

    // Exactly: OP_RETURN, the tag, the currency code, the count. Nothing else.
    CScript::const_iterator it{script.begin()};
    opcodetype opcode;
    std::vector<unsigned char> tag, code, number;
    if (!script.GetOp(it, opcode) || opcode != OP_RETURN) return MintMarkerKind::MALFORMED;
    if (!script.GetOp(it, opcode, tag) || opcode != MINT_TAG.size()) return MintMarkerKind::MALFORMED;
    if (!script.GetOp(it, opcode, code) || opcode != code.size() || code.empty() || code.size() > MAX_CURRENCY_CODE_LENGTH) return MintMarkerKind::MALFORMED;
    if (!script.GetOp(it, opcode, number) || opcode != 4 || number.size() != 4) return MintMarkerKind::MALFORMED;
    if (it != script.end()) return MintMarkerKind::MALFORMED;
    for (const unsigned char c : code) {
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return MintMarkerKind::MALFORMED;
    }

    currency.assign(code.begin(), code.end());
    count = static_cast<uint32_t>(number[0]) | (static_cast<uint32_t>(number[1]) << 8) |
            (static_cast<uint32_t>(number[2]) << 16) | (static_cast<uint32_t>(number[3]) << 24);
    // The one way to write this marker: the script it was read from.
    if (MintMarkerScript(currency, count) != script) return MintMarkerKind::MALFORMED;
    return MintMarkerKind::MARKER;
}

CoinbaseMint ReadCoinbaseMint(const std::vector<CTxOut>& vout)
{
    CoinbaseMint mint;
    mint.is_mint.assign(vout.size(), false);
    bool run_closed{false}; // a run was read and an ordinary output followed it

    size_t i{0};
    while (i < vout.size()) {
        std::string currency;
        uint32_t count{0};
        const MintMarkerKind kind{ReadMintMarker(vout[i].scriptPubKey, currency, count)};
        if (kind == MintMarkerKind::NOT_A_MARKER) {
            if (!mint.outputs.empty()) run_closed = true;
            mint.miner_value += vout[i].nValue;
            ++i;
            continue;
        }
        // A marker, or something that starts like one.
        if (kind == MintMarkerKind::MALFORMED ||
            run_closed ||                                       // one run only
            vout[i].nValue != 0 ||
            count == 0 || count > static_cast<uint32_t>(MINT_OUTPUTS_PER_BLOCK) ||
            count > vout.size() - i - 1 ||                      // the payments announced are there
            mint.groups.size() >= static_cast<size_t>(MINT_GROUPS_PER_BLOCK)) {
            mint.well_formed = false;
            return mint;
        }
        for (const auto& group : mint.groups) {
            if (group.first == currency) { // one group per currency
                mint.well_formed = false;
                return mint;
            }
        }
        mint.outputs.push_back(vout[i]);
        mint.is_mint[i] = true;
        for (size_t j = i + 1; j <= i + count; ++j) {
            std::string ignored_currency;
            uint32_t ignored_count{0};
            if (vout[j].nValue <= 0 || !MoneyRange(vout[j].nValue) ||
                ReadMintMarker(vout[j].scriptPubKey, ignored_currency, ignored_count) != MintMarkerKind::NOT_A_MARKER) {
                mint.well_formed = false;
                return mint;
            }
            // The amount of a mint has no limit but the number format: each
            // payment is an ordinary output (MAX_MONEY at most, checked above),
            // their total at most MAX_BLOCK_MINT.
            if (vout[j].nValue > MAX_BLOCK_MINT - mint.total) {
                mint.well_formed = false;
                return mint;
            }
            mint.total += vout[j].nValue;
            mint.outputs.push_back(vout[j]);
            mint.is_mint[j] = true;
        }
        mint.groups.emplace_back(currency, count);
        i += static_cast<size_t>(count) + 1;
    }

    size_t payments{0};
    for (const auto& group : mint.groups) payments += group.second;
    if (payments > static_cast<size_t>(MINT_OUTPUTS_PER_BLOCK)) mint.well_formed = false;
    return mint;
}

std::vector<CTxOut> BuildMintOutputs(const std::vector<std::pair<std::string, std::vector<CTxOut>>>& payments_by_currency)
{
    std::vector<CTxOut> outputs;
    for (const auto& [currency, payments] : payments_by_currency) {
        if (payments.empty()) continue;
        outputs.emplace_back(0, MintMarkerScript(currency, static_cast<uint32_t>(payments.size())));
        outputs.insert(outputs.end(), payments.begin(), payments.end());
    }
    return outputs;
}

bool CheckCoinbaseMint(const CTransaction& coinbase, const std::vector<CTxOut>* expected,
                       CoinbaseMint& mint, std::string& reject_reason)
{
    mint = ReadCoinbaseMint(coinbase.vout);
    if (!mint.well_formed) {
        reject_reason = "bad-o-mint-malformed";
        return false;
    }
    if (expected == nullptr) return true;
    if (mint.outputs == *expected) return true;
    if (mint.outputs.empty()) {
        reject_reason = "bad-o-mint-missing";
    } else if (expected->empty()) {
        reject_reason = "bad-o-mint-unexpected";
    } else {
        reject_reason = "bad-o-mint-mismatch";
    }
    return false;
}

} // namespace OConsensus
