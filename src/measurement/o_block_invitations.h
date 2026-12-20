// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_MEASUREMENT_O_BLOCK_INVITATIONS_H
#define BITCOIN_MEASUREMENT_O_BLOCK_INVITATIONS_H

#include <measurement/measurement_system.h>
#include <primitives/o_transactions.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <uint256.h>

#include <cstdint>
#include <string>
#include <vector>

class BlockValidationState;
class CBlock;

namespace OConsensus {
class CIdentityUserDB;
}

/**
 * The invitations a block carries (issue #16).
 *
 * Decided 13 December 2026: nobody invites. The people asked to measure a
 * water price or an exchange rate are drawn at random from the pool of
 * eligible users, and the invitations travel as extra outputs on the miner's
 * reward transaction, as the mint does. Someone who holds an unanswered
 * invitation stays in the draw.
 *
 * Every node computes the invitations of a block from the state after the
 * block before (the identity database, the measurements stored, the hash and
 * the time of that block) and refuses a block whose reward transaction
 * carries other invitations, more, fewer, or in another order.
 *
 * Layout: one output per invitation, value 0, script = the invitation message
 * (CMeasurementInviteData::ToScript). Order: by O currency code; for one
 * currency the water price draw, then the exchange rate draw; inside a draw,
 * the order drawn.
 *
 * Which currencies. A currency whose pool of eligible users is smaller than
 * the minimum of the network (Consensus::Params::o_min_measurer_pool: 100 on
 * the main network, 10 on the test networks) gets no invitation, of either
 * kind (decided 15 December 2026).
 *
 * How many. For one currency and one kind of measurement:
 *   - the number of measurements wanted in a day is MEASUREMENT_TARGET_PER_DAY;
 *   - the measurements stored in the 24 hours that end at the block before
 *     are counted; what is missing is divided by the share of invitations
 *     answered;
 *   - that share is measured on invitations whose time to answer is over:
 *     those of this currency and this kind made in the 24 hours that ended
 *     INVITE_ANSWER_SECONDS_OFFLINE (72 hours) before the block before. Of
 *     those, how many served. Under MIN_INVITATIONS_FOR_MEASURED_SHARE of
 *     them (and so for the first four days of a chain) it is
 *     ASSUMED_ANSWERS_PER_100_INVITATIONS. It is never taken above one answer
 *     per invitation, nor below MIN_ANSWERS_PER_100_INVITATIONS;
 *   - at most INVITATIONS_PER_DRAW, nobody twice in one draw, and at most
 *     MAX_INVITATIONS_PER_BLOCK in a block, shared equally between the draws.
 * So invitations go out at every block until the day's number is reached.
 *
 * The share is measured on invitations whose 72 hours are over (decided 13
 * and 14 December 2026). It was measured on the invitations of the last 24
 * hours, which had had no time to be answered: the share fell to its floor
 * from the second block of a day. It follows a change in how people answer
 * three days late.
 *
 * The invitations already out are subtracted from what a draw asks for
 * (decided 13 December 2026): out means it has not served and was made in the
 * last INVITE_ANSWER_SECONDS_OFFLINE (72 hours, the longest time to answer),
 * for this currency and this kind. So a block sends what is wanted beyond
 * what is still out, and nothing when as many are out as are wanted.
 *
 * Validators (issue #19, decided 15 and 16 December 2026). Validators are
 * drawn and invited by the block as measurers are. A measurement made by an
 * invited person waits until it holds VALIDATORS_PER_MEASUREMENT invitations
 * to validate it. A block carries them first, before the invitations to
 * measure, for the measurement that has waited longest first, and they count
 * in MAX_INVITATIONS_PER_BLOCK: the draws to measure share what is left. The
 * validators come from the eligible users of the currency of the measurement
 * (the same pool, the same minimum), without the measurer and without the
 * people already invited to validate it. The message says the kind (an
 * offline water price, an online one, an exchange rate) and names the
 * measurement. The time to answer is the measurer's: 24 hours online, 72
 * hours offline. Reading an answer, the third validator and the replacement
 * of a silent one are not here.
 *
 * The figures below are settings, generous on purpose for a test network and
 * for the beginning, when blocks carry little else (13 December 2026: "for
 * testing and at the beginning we need more"). They are not decided amounts.
 */
namespace OMeasurement {

class CMeasurementDB;

/** Measurements wanted per currency, per kind of measurement, per day. */
inline constexpr int MEASUREMENT_TARGET_PER_DAY{200};
/** The day over which the measurements stored are counted. */
inline constexpr int64_t MEASUREMENT_TARGET_WINDOW_SECONDS{24 * 60 * 60};
/** Of 100 invitations, how many are expected to bring a measurement, as long
 *  as too few have had their time to answer to measure it. */
inline constexpr int ASSUMED_ANSWERS_PER_100_INVITATIONS{50};
/** From how many invitations whose time to answer is over the share answered is measured. */
inline constexpr int MIN_INVITATIONS_FOR_MEASURED_SHARE{20};
/** The measured share is not taken below this many answers for 100
 *  invitations: one for ten (decided 14 December 2026). Where nobody answers,
 *  a currency then has at most ten times the day's number out for one kind. */
inline constexpr int MIN_ANSWERS_PER_100_INVITATIONS{10};
/** The invitations the share is measured on were made in a window this long,
 *  which ends INVITE_ANSWER_SECONDS_OFFLINE before the block before. */
inline constexpr int64_t ANSWER_SHARE_WINDOW_SECONDS{24 * 60 * 60};
/** Most invitations of one draw (one currency, one kind, one block). */
inline constexpr int INVITATIONS_PER_DRAW{50};
/** Most invitations of one block, all currencies and both kinds together.
 *  An invitation output weighs at most INVITATION_OUTPUT_MAX_WEIGHT, so 1,000
 *  of them take about a seventh of the weight of a block. */
inline constexpr int MAX_INVITATIONS_PER_BLOCK{1000};
inline constexpr int64_t INVITATION_OUTPUT_MAX_WEIGHT{4 * 144};
/** An invitation to validate names its measurement: 32 bytes more. */
inline constexpr int64_t VALIDATION_INVITATION_OUTPUT_MAX_WEIGHT{4 * 176};

/** How many invitations a draw wants, before the limits of the pool, of the
 *  draw and of the block: what is missing of the day's number, divided by the
 *  share of invitations answered, rounded up. The share is `settled_served`
 *  for `settled_invitations` (the invitations whose time to answer is over,
 *  and those of them that served), or assumed when there are too few.
 *  Nothing once the number is reached. */
int InvitationsWanted(int measurements_in_window, int settled_invitations, int settled_served);

/** One draw: the eligible users of a currency, for one kind of measurement. */
struct InvitationDraw {
    std::string o_currency;        //!< "OUSD"
    MeasurementType type;          //!< WATER_PRICE or EXCHANGE_RATE
    std::vector<CPubKey> pool;     //!< the eligible users of the currency
    int measurements_in_window{0}; //!< measurements of this kind stored in the day
    int settled_invitations{0};    //!< invitations of this kind whose time to answer is over (made in the day that ended 72 hours before)
    int settled_served{0};         //!< those of them that served
    int open_invitations{0};       //!< invitations of this kind still out: not served, made in the last 72 hours
};

/** The invitations of a block from its draws. Pure: reads nothing else. The
 *  result does not depend on the order the draws are given in. */
std::vector<OTransactions::CMeasurementInviteData> DrawBlockInvitations(std::vector<InvitationDraw> draws,
                                                                        const uint256& previous_block_hash,
                                                                        int64_t previous_block_time, int height,
                                                                        int already_in_block = 0);

/** The seed of the draw of the validators of one measurement at one block. */
uint256 ValidatorDrawSeed(const uint256& previous_block_hash, const uint256& measurement_id, int height);

/** The time to answer an invitation of this kind (the byte of the message):
 *  24 hours for an online validation, 72 hours for everything else. An
 *  invitation to measure has 72 hours and the measurement itself is held to 24
 *  when it is an online one. */
int64_t InvitationAnswerSeconds(uint8_t kind);

/** The invitations of the block at `height`, from the two databases as the
 *  block before left them. `min_pool` is the minimum pool of the network. */
std::vector<OTransactions::CMeasurementInviteData> BlockInvitations(const OConsensus::CIdentityUserDB& identity_db,
                                                                    const CMeasurementDB& measurement_db,
                                                                    const uint256& previous_block_hash,
                                                                    int64_t previous_block_time, int height, int min_pool);

/** The outputs that carry these invitations. */
std::vector<CTxOut> InvitationOutputs(const std::vector<OTransactions::CMeasurementInviteData>& invitations);

/** The same, from the databases of this node. Nothing when one is missing. */
std::vector<CTxOut> ExpectedInvitationOutputs(const uint256& previous_block_hash, int64_t previous_block_time, int height, int min_pool);

/** The outputs of a reward transaction that are invitations, in order. */
std::vector<CTxOut> ReadInvitationOutputs(const CTransaction& coinbase);

/** Check the invitations of a block against those this node computes.
 *
 *  `recompute` is false for a block this node has already applied (it is read
 *  again at startup): the state it was checked against is gone, and nothing is
 *  checked. Returns false with the reason bad-o-invitations-mismatch. */
bool CheckBlockInvitations(const CBlock& block, const uint256& previous_block_hash, int64_t previous_block_time,
                           int height, int min_pool, bool recompute, BlockValidationState& state);

} // namespace OMeasurement

#endif // BITCOIN_MEASUREMENT_O_BLOCK_INVITATIONS_H
