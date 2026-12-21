// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_O_TX_VALIDATION_H
#define BITCOIN_CONSENSUS_O_TX_VALIDATION_H

#include <consensus/brightid_integration.h>
#include <consensus/validation.h>
#include <measurement/measurement_system.h>
#include <primitives/o_transactions.h>
#include <primitives/transaction.h>

class CBlockIndex;

namespace OConsensus {

/**
 * Validate and process O-specific transactions
 * 
 * These functions are called during block validation to process
 * BrightID verifications, water price measurements, and exchange rate measurements.
 */

/**
 * Process all O-specific transactions in a block
 * 
 * Called during ConnectBlock to extract and store O data in databases.
 * 
 * @param block The block containing transactions
 * @param pindex Block index with height and timestamp
 * @return true if all O transactions are valid, false otherwise
 */
bool ProcessOTransactions(const CBlock& block, const CBlockIndex* pindex);

/** Note in the open journal (consensus/o_block_undo.h) the value every record
 *  named by the block's messages has now: the invitations of its reward
 *  transaction, and for each O transaction the user, the measurement, the
 *  invitation it answers, or the measurement it validates. Nothing is checked
 *  and nothing is written: a message that ProcessOTransactions then refuses
 *  leaves an entry that puts back what is already there. */
void NoteOBlockRecords(const CBlock& block);

/** Issue #19, a validator who does not answer is replaced. The seats that were
 *  not answered and whose time ended before the time of the block are given up
 *  (is_expired written on the invitation), before the block's own messages are
 *  read: the measurement waits again and the next block draws somebody else.
 *  An answer in this same block is refused by the same comparison.
 *  NoteSilentSeats notes them in the open journal, nothing written;
 *  ReleaseSilentSeats writes them and says how many. */
void NoteSilentSeats(int64_t block_time);
int ReleaseSilentSeats(int64_t block_time);

/** Issue #16, a measurement is paid once. The measurements whose payments the
 *  block carries (those owed after the block before: OMeasurement::
 *  PaidMeasurements, the list the block was checked against) are marked paid
 *  before the block's own messages are read, so an answer read in this block
 *  makes a measurement owed for the NEXT block. `previous_block_time` is the
 *  time of the block before. NotePaidMeasurements notes them in the open
 *  journal, nothing written; MarkMeasurementsPaid writes the marks, says how
 *  many, and throws when one cannot be written. */
void NotePaidMeasurements(int64_t previous_block_time);
int MarkMeasurementsPaid(int64_t previous_block_time);

/** The record kept for a water price carried by a transaction. The price keeps
 *  its scale (millionths of the fiat unit, OMeasurement::WATER_PRICE_UNITS). */
OMeasurement::WaterPriceMeasurement WaterPriceRecordFromTx(const OTransactions::CWaterPriceMeasurementData& data, int height, int64_t block_time);
/*  The record is dated `block_time`, the time of the block that stores it,
 *  the same on every node. The date the sender wrote stays in the message and
 *  is not kept in the record: no window of time reads it. */

/** The record kept for an exchange rate carried by a transaction. The rate is
 *  kept as a plain number (1.5), the scale of a water price average. */
OMeasurement::ExchangeRateMeasurement ExchangeRateRecordFromTx(const OTransactions::CExchangeRateMeasurementData& data, int height, int64_t block_time);

/**
 * Validate and process a user verification transaction
 * 
 * Supports multiple identity providers (BrightID, KYC, WorldCoin, etc.)
 * 
 * Validates:
 * - Identity provider signature is valid
 * - User signature proves ownership of o_pubkey
 * - No duplicate verification for same user_id + provider
 * - Country code is valid
 * 
 * @param data The verification data
 * @param tx The transaction containing this data
 * @param height Block height
 * @param block_time Time of the block being processed. Every date is judged
 *        against it, never against the clock of the node.
 * @return true if valid and processed, false otherwise
 */
bool ProcessUserVerification(
    const OTransactions::CUserVerificationData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time
);

/**
 * Validate and process a water price measurement transaction
 * 
 * Validates:
 * - Measurer is verified in BrightID database
 * - Has valid measurement invitation
 * - Price is reasonable (anti-spam)
 * - Proof data is valid (URL accessible or GPS valid)
 * - Signature is valid
 * 
 * @param data The measurement data
 * @param tx The transaction containing this data
 * @param height Block height
 * @param block_time Time of the block being processed. Every date is judged
 *        against it, never against the clock of the node.
 * @return true if valid and processed, false otherwise
 */
bool ProcessWaterPriceMeasurement(
    const OTransactions::CWaterPriceMeasurementData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time
);

/**
 * Validate and process an exchange rate measurement transaction
 * 
 * Validates:
 * - Measurer is verified
 * - Has valid measurement invitation
 * - Exchange rate is reasonable
 * - Currencies exist
 * - Signature is valid
 * 
 * @param data The measurement data
 * @param tx The transaction containing this data
 * @param height Block height
 * @param block_time Time of the block being processed. Every date is judged
 *        against it, never against the clock of the node.
 * @return true if valid and processed, false otherwise
 */
bool ProcessExchangeRateMeasurement(
    const OTransactions::CExchangeRateMeasurementData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time
);

/**
 * Validate identity provider signature
 * 
 * Verifies that the identity provider's signature is valid for the given data.
 * Supports multiple providers: BrightID, KYC systems, WorldCoin, etc.
 * 
 * @param data The verification data
 * @return true if signature is valid
 */
bool ValidateProviderSignature(const OTransactions::CUserVerificationData& data);

/**
 * Validate user's signature on verification
 * 
 * Verifies that the user actually owns the o_pubkey they're linking to.
 * 
 * @param data The verification data
 * @return true if user signature is valid
 */
bool ValidateUserSignature(const OTransactions::CUserVerificationData& data);

/**
 * Validate and process a measurement validation transaction
 * 
 * Validates:
 * - Validator is verified
 * - Measurement exists in database
 * - Validator hasn't already validated this measurement
 * - Signature is valid
 * 
 * Updates validator list in the measurement database.
 * 
 * @param data The validation data
 * @param tx The transaction containing this data
 * @param height Block height
 * @param block_time Time of the block being processed. Every date is judged
 *        against it, never against the clock of the node.
 * @return true if valid and processed, false otherwise
 */
bool ProcessMeasurementValidation(
    const OTransactions::CMeasurementValidationData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time
);

/**
 * Validate and process a measurement invitation transaction
 * 
 * Validates:
 * - Invitation ID is unique
 * - Invited user exists and is verified
 * - Expiration time is reasonable
 * - System signature is valid (TODO)
 * 
 * Stores invitation in measurement database.
 * 
 * @param data The invitation data
 * @param tx The transaction containing this data
 * @param height Block height
 * @param block_time Time of the block being processed. Every date is judged
 *        against it, never against the clock of the node.
 * @return true if valid and processed, false otherwise
 */
bool ProcessMeasurementInvite(
    const OTransactions::CMeasurementInviteData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time
);

/**
 * Validate measurement invitation
 * 
 * Checks that the measurer has a valid invitation to submit this measurement.
 * 
 * @param invite_id The invitation ID
 * @param measurer The public key of the measurer
 * @param type The kind of measurement submitted: the invitation must be for that kind
 * @param currency The currency measured: when the invitation names a currency, it must be this one
 * @param other_currency For an exchange rate, the second currency of the pair (or empty)
 * @param block_time Time of the block: the answer must be in time by then
 * @param offline The measurement is an offline one (a picture and a place as proof): 72 hours to
 *        answer from the block that carried the invitation, instead of 24 for an online one
 * @return true if the invitation covers this measurement, has not served and is answered in time
 *
 * An exchange rate invitation for "USD" covers one pair, in one order: "OUSD"
 * as `currency` and "USD" as `other_currency`.
 */
bool ValidateMeasurementInvitation(const uint256& invite_id, const CPubKey& measurer,
                                   OMeasurement::MeasurementType type, const std::string& currency,
                                   const std::string& other_currency, int64_t block_time, bool offline = false);

/**
 * Validate water price proof
 * 
 * Validates the proof data (URL or GPS+photo) for a water price measurement.
 * 
 * @param proof_type "url" or "gps_photo"
 * @param proof_data The proof string (URL or GPS coords + hash)
 * @param currency_code The currency being measured
 * @return true if proof is valid
 */
bool ValidateWaterPriceProof(
    const std::string& proof_type,
    const std::string& proof_data,
    const std::string& currency_code
);

/**
 * Check if measurer is verified for measurements
 * 
 * @param measurer The public key of the measurer
 * @param block_time Time of the block: a verification that has run out by then does not count
 * @return true if measurer is verified in the identity database
 */
bool IsMeasurerVerified(const CPubKey& measurer, int64_t block_time);

/** The key of an identity is changed at most once in this time, counted by
 *  the time of the blocks from the block that set the key, the first
 *  verification included (decided 17 December 2026). */
inline constexpr int64_t KEY_CHANGE_SECONDS{30 * 24 * 60 * 60};

/** A key linked by mistake: after a change of key, the identity provider may
 *  change the key once more without waiting KEY_CHANGE_SECONDS, within this
 *  time of the change, by the time of the blocks. One correction for one
 *  change; KEY_CHANGE_SECONDS are then counted from the correction (decided
 *  17 December 2026). */
inline constexpr int64_t KEY_CORRECTION_SECONDS{7 * 24 * 60 * 60};

/** Does this user's verification still run at the time of the block? Its last
 *  second is `expiration_timestamp` itself. */
inline bool VerificationRunsAt(const VerifiedUser& user, int64_t block_time)
{
    return user.expiration_timestamp >= block_time;
}

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_O_TX_VALIDATION_H

