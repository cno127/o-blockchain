// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <measurement/o_block_invitations.h>

#include <consensus/o_brightid_db.h>
#include <consensus/validation.h>
#include <hash.h>
#include <measurement/o_invitation_draw.h>
#include <measurement/o_measurement_db.h>
#include <primitives/block.h>
#include <tinyformat.h>

#include <algorithm>
#include <limits>
#include <map>
#include <tuple>

namespace OMeasurement {

namespace {
//! The byte an invitation message carries for a kind of measurement.
uint8_t KindByte(MeasurementType type) { return type == MeasurementType::WATER_PRICE ? 0x02 : 0x03; }

//! Water before exchange rate.
int KindOrder(MeasurementType type) { return type == MeasurementType::WATER_PRICE ? 0 : 1; }

//! An O currency with a national currency: "OUSD" measures "USD".
bool HasFiat(const std::string& o_currency) { return o_currency.size() == 4 && o_currency[0] == 'O'; }
} // namespace

int InvitationsWanted(int measurements_in_window, int settled_invitations, int settled_served)
{
    if (measurements_in_window >= MEASUREMENT_TARGET_PER_DAY) return 0;
    const int64_t missing{MEASUREMENT_TARGET_PER_DAY - std::max(measurements_in_window, 0)};
    // The share of invitations answered, as `answers` for `sent`. Whole numbers only.
    int64_t answers{ASSUMED_ANSWERS_PER_100_INVITATIONS};
    int64_t sent{100};
    if (settled_invitations >= MIN_INVITATIONS_FOR_MEASURED_SHARE) {
        sent = settled_invitations;
        answers = std::clamp<int64_t>(settled_served, 0, sent); // one answer per invitation at most
        if (answers * 100 < sent * MIN_ANSWERS_PER_100_INVITATIONS) {
            answers = MIN_ANSWERS_PER_100_INVITATIONS;
            sent = 100;
        }
    }
    const int64_t wanted{(missing * sent + answers - 1) / answers};
    return static_cast<int>(std::min<int64_t>(wanted, std::numeric_limits<int>::max()));
}

std::vector<OTransactions::CMeasurementInviteData> DrawBlockInvitations(std::vector<InvitationDraw> draws,
                                                                        const uint256& previous_block_hash,
                                                                        int64_t previous_block_time, int height)
{
    std::vector<OTransactions::CMeasurementInviteData> invitations;
    // Only what can be measured, and one draw per currency and kind.
    draws.erase(std::remove_if(draws.begin(), draws.end(), [](const InvitationDraw& draw) {
                    return !HasFiat(draw.o_currency) || draw.pool.empty() ||
                           (draw.type != MeasurementType::WATER_PRICE && draw.type != MeasurementType::EXCHANGE_RATE);
                }),
                draws.end());
    std::stable_sort(draws.begin(), draws.end(), [](const InvitationDraw& a, const InvitationDraw& b) {
        return std::make_tuple(a.o_currency, KindOrder(a.type)) < std::make_tuple(b.o_currency, KindOrder(b.type));
    });
    draws.erase(std::unique(draws.begin(), draws.end(), [](const InvitationDraw& a, const InvitationDraw& b) {
                    return a.o_currency == b.o_currency && a.type == b.type;
                }),
                draws.end());

    // What each draw asks for, then the block's number shared equally.
    std::vector<int> asked;
    int asking{0};
    for (const InvitationDraw& draw : draws) {
        // What is wanted, less what is already out and may still be answered.
        const int wanted{InvitationsWanted(draw.measurements_in_window, draw.settled_invitations, draw.settled_served)};
        asked.push_back(std::max(0, wanted - std::min(wanted, std::max(draw.open_invitations, 0))));
        if (asked.back() > 0) ++asking;
    }
    if (asking == 0) return invitations;
    const int per_draw{std::min(INVITATIONS_PER_DRAW, std::max(1, MAX_INVITATIONS_PER_BLOCK / asking))};

    for (size_t i = 0; i < draws.size(); ++i) {
        // More draws than the block's number: one each, until it is reached.
        if (static_cast<int>(invitations.size()) >= MAX_INVITATIONS_PER_BLOCK) break;
        const int count{std::min(asked[i], per_draw)};
        if (count <= 0) continue;
        const InvitationDraw& draw{draws[i]};
        const uint256 seed{InvitationDrawSeed(previous_block_hash, draw.o_currency, draw.type, height)};
        for (const CPubKey& user : DrawMeasurers(draw.pool, count, seed)) {
            OTransactions::CMeasurementInviteData data;
            HashWriter id{};
            id << std::string{"O/measurement-invitation/1"} << seed << user;
            data.invite_id = id.GetSHA256();
            data.invited_user = user;
            data.measurement_type = KindByte(draw.type);
            data.currency_code = draw.o_currency.substr(1);
            // The record is dated by the block that carries the invitation
            // (ProcessOTransactions). These two say the same from the block
            // before, the only date known when the block is built.
            data.created_at = previous_block_time;
            data.expires_at = previous_block_time + INVITE_ANSWER_SECONDS_OFFLINE;
            data.block_height = height;
            invitations.push_back(std::move(data));
        }
    }
    return invitations;
}

std::vector<OTransactions::CMeasurementInviteData> BlockInvitations(const OConsensus::CIdentityUserDB& identity_db,
                                                                    const CMeasurementDB& measurement_db,
                                                                    const uint256& previous_block_hash,
                                                                    int64_t previous_block_time, int height, int min_pool)
{
    if (previous_block_time <= 0) return {};
    std::vector<InvitationDraw> draws;
    const int64_t from{previous_block_time - MEASUREMENT_TARGET_WINDOW_SECONDS};
    for (auto& [o_currency, pool] : EligibleMeasurersByCurrency(identity_db, previous_block_time)) {
        if (!HasFiat(o_currency) || pool.empty()) continue;
        // Too few eligible users for their measurements to mean something: nobody is invited.
        if (pool.size() < static_cast<size_t>(std::max(min_pool, 1))) continue;
        const std::string fiat{o_currency.substr(1)};
        // Every count is read from an index: no record is read for them.
        const auto as_int{[](size_t count) { return static_cast<int>(std::min<size_t>(count, std::numeric_limits<int>::max())); }};
        const int water{as_int(measurement_db.CountWaterPricesInRange(fiat, from, previous_block_time))};
        const int rates{as_int(measurement_db.CountExchangeRatesInRange(o_currency, fiat, from, previous_block_time))};
        // The invitations still out: not served, made in the last 72 hours (the longest time to answer).
        const int64_t answerable_from{previous_block_time - INVITE_ANSWER_SECONDS_OFFLINE};
        // The invitations whose time to answer is over: made in the day before that. The share
        // answered is measured on them: how many were made, how many of those did not serve.
        const int64_t settled_from{answerable_from - ANSWER_SHARE_WINDOW_SECONDS};
        const int64_t settled_to{answerable_from - 1};
        for (const MeasurementType type : {MeasurementType::WATER_PRICE, MeasurementType::EXCHANGE_RATE}) {
            const int made{as_int(measurement_db.CountInvitesInRange(type, fiat, settled_from, settled_to))};
            const int not_served{as_int(measurement_db.CountOpenInvitesInRange(type, fiat, settled_from, settled_to))};
            const int out{as_int(measurement_db.CountOpenInvitesInRange(type, fiat, answerable_from, std::numeric_limits<int64_t>::max()))};
            draws.push_back({o_currency, type, pool, type == MeasurementType::WATER_PRICE ? water : rates,
                             made, std::max(0, made - not_served), out});
        }
    }
    return DrawBlockInvitations(std::move(draws), previous_block_hash, previous_block_time, height);
}

std::vector<CTxOut> InvitationOutputs(const std::vector<OTransactions::CMeasurementInviteData>& invitations)
{
    std::vector<CTxOut> outputs;
    outputs.reserve(invitations.size());
    for (const auto& invitation : invitations) outputs.emplace_back(0, invitation.ToScript());
    return outputs;
}

std::vector<CTxOut> ExpectedInvitationOutputs(const uint256& previous_block_hash, int64_t previous_block_time, int height, int min_pool)
{
    if (!OConsensus::g_brightid_db || !g_measurement_db) return {};
    return InvitationOutputs(BlockInvitations(*OConsensus::g_brightid_db, *g_measurement_db, previous_block_hash, previous_block_time, height, min_pool));
}

std::vector<CTxOut> ReadInvitationOutputs(const CTransaction& coinbase)
{
    std::vector<CTxOut> outputs;
    for (const CTxOut& output : coinbase.vout) {
        OTransactions::CMeasurementInviteData data;
        if (OTransactions::CMeasurementInviteData::FromScript(output.scriptPubKey, data)) outputs.push_back(output);
    }
    return outputs;
}

bool CheckBlockInvitations(const CBlock& block, const uint256& previous_block_hash, int64_t previous_block_time,
                           int height, int min_pool, bool recompute, BlockValidationState& state)
{
    if (!recompute) return true;
    if (block.vtx.empty() || !block.vtx[0] || !block.vtx[0]->IsCoinBase()) {
        if (state.IsValid()) state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-o-invitations-mismatch", "no reward transaction");
        return false;
    }
    const std::vector<CTxOut> expected{ExpectedInvitationOutputs(previous_block_hash, previous_block_time, height, min_pool)};
    const std::vector<CTxOut> carried{ReadInvitationOutputs(*block.vtx[0])};
    if (carried == expected) return true;
    if (state.IsValid()) {
        state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-o-invitations-mismatch",
                      strprintf("invitations in the reward transaction: %d carried, %d expected at height %d",
                                static_cast<int>(carried.size()), static_cast<int>(expected.size()), height));
    }
    return false;
}

} // namespace OMeasurement
