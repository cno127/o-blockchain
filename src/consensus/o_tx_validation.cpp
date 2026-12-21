// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <consensus/o_tx_validation.h>

#include <chain.h>
#include <consensus/o_block_undo.h>
#include <consensus/o_brightid_db.h>
#include <consensus/identity_provider_registry.h>
#include <hash.h>
#include <logging.h>
#include <measurement/o_block_invitations.h>
#include <measurement/o_block_payments.h>
#include <measurement/o_measurement_db.h>
#include <primitives/block.h>
#include <pubkey.h>
#include <util/time.h>
#include <util/strencodings.h>

#include <algorithm>
#include <optional>
#include <stdexcept>

namespace OConsensus {

void NoteOBlockRecords(const CBlock& block)
{
    // Must name the same records as the Process* functions below write. One
    // that is missed is still noted right before it is written, at the cost
    // of one more store of the journal.
    for (const auto& tx : block.vtx) {
        if (tx->IsCoinBase()) {
            for (const CTxOut& output : tx->vout) {
                OTransactions::CMeasurementInviteData invitation;
                if (OTransactions::CMeasurementInviteData::FromScript(output.scriptPubKey, invitation)) OJournalInvite(invitation.invite_id);
            }
            continue;
        }
        if (!OTransactions::IsOTransaction(*tx)) continue;
        const auto tx_type{OTransactions::GetOTxType(*tx)};
        if (!tx_type.has_value()) continue;
        switch (*tx_type) {
        case OTransactions::OTxType::USER_VERIFY:
            if (const auto data{OTransactions::ExtractUserVerification(*tx)}) OJournalUser(data->identity_provider + ":" + data->user_id);
            break;
        case OTransactions::OTxType::WATER_PRICE:
            if (const auto data{OTransactions::ExtractWaterPriceMeasurement(*tx)}) {
                OJournalWaterPrice(data->GetHash());
                OJournalInvite(data->invite_id);
            }
            break;
        case OTransactions::OTxType::EXCHANGE_RATE:
            if (const auto data{OTransactions::ExtractExchangeRateMeasurement(*tx)}) {
                OJournalExchangeRate(data->GetHash());
                OJournalInvite(data->invite_id);
            }
            break;
        case OTransactions::OTxType::MEASUREMENT_VALIDATION:
            if (const auto data{OTransactions::ExtractMeasurementValidation(*tx)}) {
                if (data->measurement_type == OTransactions::OTxType::WATER_PRICE) OJournalWaterPrice(data->measurement_id);
                if (data->measurement_type == OTransactions::OTxType::EXCHANGE_RATE) OJournalExchangeRate(data->measurement_id);
                // The invitation of the validator serves with the answer.
                if (OMeasurement::g_measurement_db) {
                    const auto seat{OMeasurement::g_measurement_db->ReadValidationSeat(data->measurement_id, data->validator.GetPubKey())};
                    if (seat.has_value()) OJournalInvite(seat->invite_id);
                }
            }
            break;
        default:
            break;
        }
    }
}

void NoteSilentSeats(int64_t block_time)
{
    if (!OMeasurement::g_measurement_db) return;
    for (const uint256& seat : OMeasurement::g_measurement_db->SilentValidationSeats(block_time)) OJournalInvite(seat);
}

int ReleaseSilentSeats(int64_t block_time)
{
    if (!OMeasurement::g_measurement_db) return 0;
    int released{0};
    for (const uint256& seat : OMeasurement::g_measurement_db->SilentValidationSeats(block_time)) {
        auto invite{OMeasurement::g_measurement_db->ReadInvite(seat)};
        if (!invite.has_value() || invite->is_used || invite->is_expired || invite->expires_at >= block_time) continue;
        OJournalInvite(seat);
        invite->is_expired = true;
        if (OMeasurement::g_measurement_db->WriteInvite(seat, *invite)) ++released;
    }
    if (released > 0) LogPrintf("O Validation: %d validators did not answer in their time; their seats are free\n", released);
    return released;
}

void NotePaidMeasurements(int64_t previous_block_time)
{
    if (!OMeasurement::g_measurement_db) return;
    for (const auto& [id, type] : OMeasurement::PaidMeasurements(*OMeasurement::g_measurement_db, previous_block_time)) {
        if (type == OMeasurement::MeasurementType::EXCHANGE_RATE) OJournalExchangeRate(id); else OJournalWaterPrice(id);
    }
}

int MarkMeasurementsPaid(int64_t previous_block_time)
{
    if (!OMeasurement::g_measurement_db) return 0;
    auto& db{*OMeasurement::g_measurement_db};
    int marked{0};
    // The list is read whole before the first write: a mark takes its
    // measurement out of the list.
    for (const auto& [id, type] : OMeasurement::PaidMeasurements(db, previous_block_time)) {
        bool written{false};
        if (type == OMeasurement::MeasurementType::EXCHANGE_RATE) {
            auto record{db.ReadExchangeRate(id)};
            if (!record.has_value()) continue;
            OJournalExchangeRate(id);
            record->is_paid = true;
            written = db.WriteExchangeRate(id, *record);
        } else {
            auto record{db.ReadWaterPrice(id)};
            if (!record.has_value()) continue;
            OJournalWaterPrice(id);
            record->is_paid = true;
            written = db.WriteWaterPrice(id, *record);
        }
        // A payment the block carried and that is not marked would be carried
        // again by the next block of this node, which the others refuse.
        if (!written) throw std::runtime_error("the paid mark of measurement " + id.GetHex() + " could not be written");
        ++marked;
    }
    if (marked > 0) LogPrintf("O Payments: %d measurements paid by the block\n", marked);
    return marked;
}

bool ProcessOTransactions(const CBlock& block, const CBlockIndex* pindex) {
    if (!pindex) {
        LogPrintf("O Validation: Invalid block index\n");
        return false;
    }
    
    int height = pindex->nHeight;
    // Every date in the block's O transactions is judged against the time of
    // the block, the same on every node, never against this node's clock.
    const int64_t block_time = pindex->GetBlockTime();
    int processed_count = 0;
    
    // Process all transactions in the block
    for (const auto& tx : block.vtx) {
        if (tx->IsCoinBase()) {
            // The reward transaction carries the invitations of the block, one
            // per output (measurement/o_block_invitations.h). They were checked
            // against the ones every node computes before the block was
            // accepted. Nothing else is read from a reward transaction.
            for (const CTxOut& output : tx->vout) {
                OTransactions::CMeasurementInviteData invitation;
                if (!OTransactions::CMeasurementInviteData::FromScript(output.scriptPubKey, invitation)) continue;
                // The time to answer runs from this block, whatever the
                // message says from the block before.
                invitation.expires_at = block_time + OMeasurement::InvitationAnswerSeconds(invitation.measurement_type);
                if (ProcessMeasurementInvite(invitation, *tx, height, block_time)) processed_count++;
            }
            continue;
        }
        if (!OTransactions::IsOTransaction(*tx)) {
            continue;
        }
        
        auto tx_type = OTransactions::GetOTxType(*tx);
        if (!tx_type.has_value()) {
            LogPrintf("O Validation: Could not determine O transaction type\n");
            continue;  // Skip malformed O transactions
        }
        
        bool processed = false;
        
        switch (tx_type.value()) {
            case OTransactions::OTxType::USER_VERIFY: {
                auto data = OTransactions::ExtractUserVerification(*tx);
                if (data.has_value()) {
                    processed = ProcessUserVerification(data.value(), *tx, height, block_time);
                }
                break;
            }
            
            case OTransactions::OTxType::WATER_PRICE: {
                auto data = OTransactions::ExtractWaterPriceMeasurement(*tx);
                if (data.has_value()) {
                    processed = ProcessWaterPriceMeasurement(data.value(), *tx, height, block_time);
                }
                break;
            }
            
            case OTransactions::OTxType::EXCHANGE_RATE: {
                auto data = OTransactions::ExtractExchangeRateMeasurement(*tx);
                if (data.has_value()) {
                    processed = ProcessExchangeRateMeasurement(data.value(), *tx, height, block_time);
                }
                break;
            }
            
            case OTransactions::OTxType::MEASUREMENT_VALIDATION: {
                auto data = OTransactions::ExtractMeasurementValidation(*tx);
                if (data.has_value()) {
                    processed = ProcessMeasurementValidation(data.value(), *tx, height, block_time);
                }
                break;
            }
            
            case OTransactions::OTxType::MEASUREMENT_INVITE: {
                // Nobody invites (decided 13 December 2026). The invitations of
                // a block are the ones its reward transaction carries, read
                // above; one carried by an ordinary transaction is not stored.
                LogPrintf("O Validation: an invitation carried by a transaction is not accepted (the block draws them)\n");
                break;
            }
            
            default:
                LogPrintf("O Validation: Unknown O transaction type: %d\n", 
                         static_cast<int>(tx_type.value()));
                break;
        }
        
        if (processed) {
            processed_count++;
        }
    }
    
    if (processed_count > 0) {
        LogPrintf("O Validation: Processed %d O-specific transactions at height %d\n",
                 processed_count, height);
    }
    
    return true;  // Non-critical errors don't invalidate the block
}

bool ProcessUserVerification(
    const OTransactions::CUserVerificationData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time
) {
    LogPrintf("O Validation: Processing user verification [%s] for %s from %s at height %d\n",
             data.identity_provider.c_str(), data.user_id.c_str(), data.country_code.c_str(), height);
    
    // Validate data structure
    if (!data.IsValid()) {
        LogPrintf("O Validation: Invalid user verification data\n");
        return false;
    }
    
    // Validate identity provider signature
    if (!ValidateProviderSignature(data)) {
        LogPrintf("O Validation: Invalid provider signature for %s/%s\n", 
                 data.identity_provider.c_str(), data.user_id.c_str());
        return false;
    }
    
    // Validate user signature (proves ownership of o_pubkey)
    if (!ValidateUserSignature(data)) {
        LogPrintf("O Validation: Invalid user signature for %s\n", data.user_id.c_str());
        return false;
    }
    
    // Create unique user key: provider + user_id
    std::string user_key = data.identity_provider + ":" + data.user_id;
    
    // The rules of an identity (decided 13, 15 and 17 December 2026).
    const std::string o_address = HexStr(data.o_pubkey.GetPubKey());
    int64_t key_set_time = block_time;
    bool key_correction_open = false;
    if (g_brightid_db) {
        // A key belongs to one identity.
        const auto owner = g_brightid_db->GetBrightIDAddress(o_address);
        if (owner.has_value() && *owner != user_key) {
            LogPrintf("O Validation: the key named by %s belongs to another identity, not accepted\n", user_key.c_str());
            return false;
        }
        // A key an identity has left is never accepted again, for any identity.
        if (g_brightid_db->IsKeyLeft(o_address)) {
            LogPrintf("O Validation: the key named by %s is one an identity has left, not accepted\n", user_key.c_str());
            return false;
        }
        const auto existing = g_brightid_db->ReadUser(user_key);
        if (existing.has_value()) {
            // The country and the birth currency of an identity are for life.
            if (existing->context_id != data.country_code + ":" + data.birth_currency) {
                LogPrintf("O Validation: %s is %s, a verification that gives %s:%s is not accepted\n", user_key.c_str(),
                          existing->context_id.c_str(), data.country_code.c_str(), data.birth_currency.c_str());
                return false;
            }
            // Only a verification the provider dated later than the one stored.
            // Verifications are public: an earlier one sent again would bring
            // back an old key, or an old date of expiration.
            if (data.timestamp <= existing->verification_timestamp) {
                LogPrintf("O Validation: %s has a verification dated %d, one dated %d is not accepted\n", user_key.c_str(),
                          existing->verification_timestamp, data.timestamp);
                return false;
            }
            // A renewal, accepted while the verification runs or after it has
            // run out. With another key it is a change of key: the provider
            // links the new one, at most once in KEY_CHANGE_SECONDS.
            const auto current_key = g_brightid_db->GetOAddress(user_key);
            if (current_key.has_value() && *current_key == o_address) {
                key_set_time = existing->key_set_time;
                key_correction_open = existing->key_correction_open;
            } else if (current_key.has_value()) {
                const int64_t since = block_time - existing->key_set_time;
                if (since >= KEY_CHANGE_SECONDS) {
                    // A change of key. If the key is linked by mistake, it can be corrected once.
                    key_correction_open = true;
                } else if (existing->key_correction_open && since >= 0 && since <= KEY_CORRECTION_SECONDS) {
                    // The correction of a change of key. There is no second
                    // one: the next change waits KEY_CHANGE_SECONDS from here.
                } else {
                    LogPrintf("O Validation: the key of %s was set at %d, it cannot change before %d\n", user_key.c_str(),
                              existing->key_set_time, existing->key_set_time + KEY_CHANGE_SECONDS);
                    return false;
                }
            }
        }
    }
    
    // Create BrightIDUser object (note: reusing this structure for all identity providers)
    // TODO: Consider renaming to VerifiedUser in future refactor
    BrightIDUser user;
    user.brightid_address = user_key;  // Store as "provider:userid"
    user.context_id = data.country_code + ":" + data.birth_currency;  // Store country:currency
    user.verification_timestamp = data.timestamp;
    user.expiration_timestamp = data.expiration > 0 ? data.expiration : (data.timestamp + (365 * 24 * 60 * 60));
    user.status = BrightIDStatus::VERIFIED;
    user.method = BrightIDVerificationMethod::SOCIAL_GRAPH;  // Generic, provider-specific in verification_data
    user.trust_score = 1.0;  // Can be parsed from verification_data if needed
    user.is_active = true;
    user.key_set_time = key_set_time;
    user.key_correction_open = key_correction_open;
    
    // Store in database
    if (g_brightid_db) {
        OJournalUser(user_key);
        if (!g_brightid_db->WriteUser(user_key, user)) {
            LogPrintf("O Validation: Failed to write user to database\n");
            return false;
        }
        
        // Link addresses (user_key <-> o_pubkey). The link of an earlier key is removed.
        if (!g_brightid_db->LinkAddresses(user_key, o_address)) {
            LogPrintf("O Validation: Failed to link addresses\n");
            return false;
        }
        
        LogPrintf("O Validation: User verification stored: %s [%s] from %s → Birth Currency: %s\n",
                 data.user_id.c_str(), data.identity_provider.c_str(), 
                 data.country_code.c_str(), data.birth_currency.c_str());
    }
    
    return true;
}

OMeasurement::WaterPriceMeasurement WaterPriceRecordFromTx(const OTransactions::CWaterPriceMeasurementData& data, int height, int64_t block_time)
{
    OMeasurement::WaterPriceMeasurement measurement;
    measurement.measurement_id = data.GetHash();
    measurement.submitter = data.measurer.GetPubKey();
    measurement.currency_code = data.currency_code;
    measurement.price = data.price;  // paid for the container; millionths of the fiat unit, as carried (WATER_PRICE_UNITS)
    measurement.volume = static_cast<double>(data.container_quantity) / OTransactions::CONTAINER_QUANTITY_UNITS; // for display
    measurement.volume_unit = OTransactions::ContainerUnitName(data.container_unit);
    // What every average reads: the price of one liter, in whole numbers.
    measurement.price_per_liter = data.PricePerLiter().value_or(0);
    measurement.volume_microliters = OTransactions::ContainerMicroliters(data.container_quantity, data.container_unit).value_or(0); // for the record
    measurement.location = (data.proof_type == "gps_photo") ? data.proof_data : "";
    measurement.source_url = (data.proof_type == "url") ? data.proof_data : "";
    measurement.proof_image_hash = "";  // Could extract from GPS proof data
    // Dated by the block that stores it (decided 13 December 2026), not by
    // what the sender wrote: every window of time reads this date.
    measurement.timestamp = block_time;
    measurement.block_height = height;
    // Does not count until its validators have answered (issue #19).
    measurement.is_validated = false;
    measurement.validators = {};
    measurement.confidence_score = 1.0;  // Maximum confidence (in blockchain)
    measurement.invite_id = data.invite_id;
    measurement.source = (data.proof_type == "url") ? 
        OMeasurement::MeasurementSource::USER_ONLINE : 
        OMeasurement::MeasurementSource::USER_OFFLINE;
    // auto_validation will be default-initialized
    return measurement;
}

OMeasurement::ExchangeRateMeasurement ExchangeRateRecordFromTx(const OTransactions::CExchangeRateMeasurementData& data, int height, int64_t block_time)
{
    OMeasurement::ExchangeRateMeasurement measurement;
    measurement.measurement_id = data.GetHash();
    measurement.submitter = data.measurer.GetPubKey();
    measurement.from_currency = data.from_currency;
    measurement.to_currency = data.to_currency;
    measurement.exchange_rate = data.GetRateAsDouble();
    measurement.location = "";  // No location for exchange rates
    measurement.source_url = data.proof_data;  // URL proof
    measurement.proof_image_hash = "";
    // Dated by the block that stores it (decided 13 December 2026), not by
    // what the sender wrote: every window of time reads this date.
    measurement.timestamp = block_time;
    measurement.block_height = height;
    // Does not count until its validators have answered (issue #19).
    measurement.is_validated = false;
    measurement.validators = {};
    measurement.invite_id = data.invite_id;
    measurement.source = OMeasurement::MeasurementSource::USER_ONLINE;
    // auto_validation will be default-initialized
    return measurement;
}

bool ProcessWaterPriceMeasurement(
    const OTransactions::CWaterPriceMeasurementData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time
) {
    LogPrintf("O Validation: Processing water price measurement for %s at height %d\n",
             data.currency_code.c_str(), height);
    
    // Validate data structure
    if (!data.IsValid()) {
        LogPrintf("O Validation: Invalid water price measurement data\n");
        return false;
    }
    
    // Validate measurer is verified
    if (!IsMeasurerVerified(data.measurer.GetPubKey(), block_time)) {
        LogPrintf("O Validation: Measurer not verified for water price measurement\n");
        return false;
    }
    
    // Validate measurement invitation
    if (!ValidateMeasurementInvitation(data.invite_id, data.measurer.GetPubKey(),
                                       OMeasurement::MeasurementType::WATER_PRICE, data.currency_code, "", block_time,
                                       /*offline=*/data.proof_type == "gps_photo")) {
        LogPrintf("O Validation: Invalid or expired measurement invitation\n");
        return false;
    }
    
    // Validate proof
    if (!ValidateWaterPriceProof(data.proof_type, data.proof_data, data.currency_code)) {
        LogPrintf("O Validation: Invalid water price proof\n");
        return false;
    }
    
    // The measurement is signed by the invited user: the key it names, over
    // every field of the message. (An invitation and the key of its user are
    // public in the block that carries them.)
    if (!data.measurer.Verify(data.GetHash(), data.signature)) {
        LogPrintf("O Validation: water price not signed by the measurer it names\n");
        return false;
    }
    
    // Store in measurement database
    if (OMeasurement::g_measurement_db) {
        const OMeasurement::WaterPriceMeasurement measurement{WaterPriceRecordFromTx(data, height, block_time)};
        
        OJournalWaterPrice(measurement.measurement_id);
        OJournalInvite(data.invite_id);
        if (!OMeasurement::g_measurement_db->WriteWaterPrice(measurement.measurement_id, measurement)) {
            LogPrintf("O Validation: Failed to write water price to database\n");
            return false;
        }
        // An invitation serves once. (Removing the block puts it back: it is in the journal.)
        if (!OMeasurement::g_measurement_db->MarkInviteUsed(data.invite_id)) {
            LogPrintf("O Validation: Failed to mark the invitation used\n");
            return false;
        }
        
        LogPrintf("O Validation: Water price stored: %s = %.6f at height %d\n",
                 data.currency_code.c_str(), data.GetPriceAsDouble(), height);
    }
    
    return true;
}

bool ProcessExchangeRateMeasurement(
    const OTransactions::CExchangeRateMeasurementData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time
) {
    LogPrintf("O Validation: Processing exchange rate measurement %s/%s at height %d\n",
             data.from_currency.c_str(), data.to_currency.c_str(), height);
    
    // Validate data structure
    if (!data.IsValid()) {
        LogPrintf("O Validation: Invalid exchange rate measurement data\n");
        return false;
    }
    
    // Validate measurer is verified
    if (!IsMeasurerVerified(data.measurer.GetPubKey(), block_time)) {
        LogPrintf("O Validation: Measurer not verified for exchange rate measurement\n");
        return false;
    }
    
    // Validate measurement invitation
    if (!ValidateMeasurementInvitation(data.invite_id, data.measurer.GetPubKey(),
                                       OMeasurement::MeasurementType::EXCHANGE_RATE, data.from_currency, data.to_currency, block_time)) {
        LogPrintf("O Validation: Invalid or expired measurement invitation\n");
        return false;
    }
    
    // TODO: Validate proof data

    // Signed by the invited user: the key the measurement names, over every field of the message.
    if (!data.measurer.Verify(data.GetHash(), data.signature)) {
        LogPrintf("O Validation: exchange rate not signed by the measurer it names\n");
        return false;
    }
    
    // Store in measurement database
    if (OMeasurement::g_measurement_db) {
        const OMeasurement::ExchangeRateMeasurement measurement{ExchangeRateRecordFromTx(data, height, block_time)};
        
        OJournalExchangeRate(measurement.measurement_id);
        OJournalInvite(data.invite_id);
        if (!OMeasurement::g_measurement_db->WriteExchangeRate(measurement.measurement_id, measurement)) {
            LogPrintf("O Validation: Failed to write exchange rate to database\n");
            return false;
        }
        // An invitation serves once.
        if (!OMeasurement::g_measurement_db->MarkInviteUsed(data.invite_id)) {
            LogPrintf("O Validation: Failed to mark the invitation used\n");
            return false;
        }
        
        LogPrintf("O Validation: Exchange rate stored: %s/%s = %.6f at height %d\n",
                 data.from_currency.c_str(), data.to_currency.c_str(), 
                 data.GetRateAsDouble(), height);
    }
    
    return true;
}

bool ValidateProviderSignature(const OTransactions::CUserVerificationData& data) {
    if (data.provider_sig.empty()) {
        LogPrintf("O Validation: Empty provider signature for provider %s\n",
                 data.identity_provider.c_str());
        return false;
    }
    
    // Check if provider is whitelisted (if whitelist is enabled)
    if (!g_identity_provider_registry.IsProviderWhitelisted(data.identity_provider)) {
        LogPrintf("O Validation: Provider %s is not whitelisted\n",
                 data.identity_provider.c_str());
        return false;
    }
    
    // Get provider's public key from registry
    auto provider_pubkey = g_identity_provider_registry.GetProviderPublicKey(data.identity_provider);
    if (!provider_pubkey.has_value()) {
        LogPrintf("O Validation: Provider %s not registered or inactive\n",
                 data.identity_provider.c_str());
        return false;
    }
    
    // From block 0 a provider key is the hybrid algorithm only (secp256k1 + ML-DSA-44, both must verify)
    if (!provider_pubkey->IsProviderKey()) {
        LogPrintf("O Validation: Provider %s has no hybrid (secp256k1 + ML-DSA-44) key\n",
                 data.identity_provider.c_str());
        return false;
    }
    
    // Verify provider signature using the hash of verification data
    uint256 hash = data.GetHash();
    bool valid = provider_pubkey->Verify(hash, data.provider_sig);
    
    if (!valid) {
        LogPrintf("O Validation: Provider signature verification failed for %s\n",
                 data.identity_provider.c_str());
    }
    
    return valid;
}

bool ValidateUserSignature(const OTransactions::CUserVerificationData& data) {
    if (data.user_sig.empty() || !data.o_pubkey.IsUserKey()) {
        LogPrintf("O Validation: Invalid user signature data - empty sig or invalid pubkey\n");
        return false;
    }
    
    // Verify that user signed the hash of the verification data
    // This proves the user owns the o_pubkey they're linking to their identity
    uint256 hash = data.GetHash();
    
    // OKey::Verify checks the signature under the algorithm the key is labelled with
    // (a user key is secp256k1 ECDSA only, checked above)
    bool valid = data.o_pubkey.Verify(hash, data.user_sig);
    
    if (!valid) {
        LogPrintf("O Validation: User signature verification failed for pubkey %s\n",
                 HexStr(data.o_pubkey.GetPubKey()).substr(0, 16).c_str());
    }
    
    return valid;
}

namespace {
//! An O currency and its fiat currency are one lane: "OUSD" and "USD".
std::string CurrencyLane(const std::string& code)
{
    return (code.size() == 4 && code[0] == 'O') ? code.substr(1) : code;
}
} // namespace

bool ValidateMeasurementInvitation(const uint256& invite_id, const CPubKey& measurer,
                                   OMeasurement::MeasurementType type, const std::string& currency,
                                   const std::string& other_currency, int64_t block_time, bool offline) {
    if (!OMeasurement::g_measurement_db) {
        return false;
    }
    
    auto invite = OMeasurement::g_measurement_db->ReadInvite(invite_id);
    if (!invite.has_value()) {
        return false;
    }
    
    // Check if invitation is for this measurer
    if (invite->invited_user != measurer) {
        return false;
    }

    // The invitation is for one kind of measurement...
    if (invite->type != type) {
        return false;
    }

    // ...and, when it names a currency, for that currency.
    if (!invite->currency_code.empty()) {
        const std::string fiat{CurrencyLane(invite->currency_code)};
        if (type == OMeasurement::MeasurementType::EXCHANGE_RATE) {
            // One pair, in one order: the O currency into its fiat currency
            // ("OUSD" into "USD"). It is the pair the averages and the count
            // of the day read; any other was stored and never read.
            if (currency != "O" + fiat || other_currency != fiat) {
                return false;
            }
        } else if (CurrencyLane(currency) != fiat) {
            return false;
        }
    }
    
    // Not expired at the time of the block (not at the time on this node's clock)
    if (invite->expires_at < block_time) {
        return false;
    }

    // Answered in time: 24 hours for an online measurement, 72 for an offline
    // one, from the time of the block that carried the invitation. Not before
    // that block either.
    const int64_t time_to_answer{offline ? OMeasurement::INVITE_ANSWER_SECONDS_OFFLINE : OMeasurement::INVITE_ANSWER_SECONDS_ONLINE};
    if (block_time < invite->created_at || block_time - invite->created_at > time_to_answer) {
        return false;
    }
    
    // Check if not already used
    if (invite->is_used) {
        return false;
    }
    
    return true;
}

bool ValidateWaterPriceProof(
    const std::string& proof_type,
    const std::string& proof_data,
    const std::string& currency_code
) {
    if (proof_type == "url") {
        // Validate URL format (basic check)
        if (proof_data.find("http://") != 0 && proof_data.find("https://") != 0) {
            return false;
        }
        
        // TODO: In production, validate that URL is accessible and contains water price
        // For now, accept valid URL format
        return proof_data.length() >= 10 && proof_data.length() <= 500;
    }
    else if (proof_type == "gps_photo") {
        // Validate GPS coordinates + photo hash format
        // Expected format: "lat,lon,photohash"
        auto parts = util::SplitString(proof_data, ',');
        if (parts.size() != 3) {
            return false;
        }
        
        // TODO: Validate GPS coordinates are reasonable
        // TODO: Validate photo hash format
        
        return true;
    }
    
    return false;
}

bool IsMeasurerVerified(const CPubKey& measurer, int64_t block_time) {
    if (!g_brightid_db) {
        return false;
    }
    
    // Get BrightID address for this O pubkey
    std::string pubkey_str = HexStr(measurer);
    auto brightid_addr = g_brightid_db->GetBrightIDAddress(pubkey_str);
    
    if (!brightid_addr.has_value()) {
        return false;
    }
    
    // The key must be the one the user is linked to now: a key the user has left does not count.
    const auto linked_key = g_brightid_db->GetOAddress(brightid_addr.value());
    if (!linked_key.has_value() || *linked_key != pubkey_str) {
        return false;
    }
    
    // Check if user is verified
    auto user = g_brightid_db->ReadUser(brightid_addr.value());
    if (!user.has_value()) {
        return false;
    }
    
    // A verification that has run out by the time of the block does not count.
    // (Nothing else marks it: a query must not write to the shared database.)
    if (!VerificationRunsAt(*user, block_time)) {
        return false;
    }
    
    return user->IsVerified() && user->IsActive();
}

namespace {
//! The answer of one invited validator, written on the record of the
//! measurement. The measurement counts once enough of them said yes.
template <typename Measurement>
void RecordValidationAnswer(Measurement& measurement, const CPubKey& validator, bool yes)
{
    (yes ? measurement.validators : measurement.validators_against).push_back(validator);
    measurement.is_validated = OMeasurement::ValidationAccepts(measurement.validators.size(), measurement.validators_against.size());
}
} // namespace

bool ProcessMeasurementValidation(
    const OTransactions::CMeasurementValidationData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time)
{
    // Basic validation
    if (!data.IsValid()) {
        LogPrintf("O Validation: Invalid measurement validation data\n");
        return false;
    }
    
    // Check validator is verified at the time of the block
    if (!IsMeasurerVerified(data.validator.GetPubKey(), block_time)) {
        LogPrintf("O Validation: Validator not verified in BrightID database\n");
        return false;
    }
    
    // Signed by the validator: the key the validation names, over every field
    // of the message (the measurement, the yes or no, the date, the notes).
    if (!data.validator.Verify(data.GetHash(), data.signature)) {
        LogPrintf("O Validation: validation not signed by the validator it names\n");
        return false;
    }
    
    // Store validation in measurement database
    if (!OMeasurement::g_measurement_db) {
        LogPrintf("O Validation: Measurement database not initialized\n");
        return false;
    }
    
    const bool for_rate{data.measurement_type == OTransactions::OTxType::EXCHANGE_RATE};
    if (!for_rate && data.measurement_type != OTransactions::OTxType::WATER_PRICE) {
        LogPrintf("O Validation: Invalid measurement type for validation: %d\n",
                 static_cast<int>(data.measurement_type));
        return false;
    }

    // Only an invited validator is read (issue #19): the holder of an
    // invitation to validate THIS measurement, which a block drew. The
    // measurer is never drawn for their own measurement.
    const CPubKey validator{data.validator.GetPubKey()};
    const auto seat{OMeasurement::g_measurement_db->ReadValidationSeat(data.measurement_id, validator)};
    if (!seat.has_value()) {
        LogPrintf("O Validation: %s was not invited to validate %s\n", HexStr(validator).c_str(), data.measurement_id.GetHex().c_str());
        return false;
    }
    // The invitation is for one kind of measurement.
    if (for_rate != (seat->type == OMeasurement::MeasurementType::ONLINE_EXCHANGE_VALIDATION)) {
        LogPrintf("O Validation: the invitation to validate %s is for another kind of measurement\n", data.measurement_id.GetHex().c_str());
        return false;
    }
    // One answer for one invitation.
    if (seat->is_used) {
        LogPrintf("O Validation: Validator already validated this measurement\n");
        return false;
    }
    // In its time, by the time of the block (24 hours online, 72 offline, from the block that carried the invitation).
    if (seat->expires_at < block_time) {
        LogPrintf("O Validation: the time to validate %s is over\n", data.measurement_id.GetHex().c_str());
        return false;
    }

    if (for_rate) {
        auto measurement = OMeasurement::g_measurement_db->ReadExchangeRate(data.measurement_id);
        if (!measurement.has_value()) {
            LogPrintf("O Validation: Exchange rate measurement not found: %s\n", data.measurement_id.GetHex().c_str());
            return false;
        }
        RecordValidationAnswer(*measurement, validator, data.validation_result);
        OJournalExchangeRate(data.measurement_id);
        OJournalInvite(seat->invite_id);
        if (!OMeasurement::g_measurement_db->WriteExchangeRate(data.measurement_id, *measurement)) return false;
    } else {
        auto measurement = OMeasurement::g_measurement_db->ReadWaterPrice(data.measurement_id);
        if (!measurement.has_value()) {
            LogPrintf("O Validation: Water price measurement not found: %s\n", data.measurement_id.GetHex().c_str());
            return false;
        }
        RecordValidationAnswer(*measurement, validator, data.validation_result);
        OJournalWaterPrice(data.measurement_id);
        OJournalInvite(seat->invite_id);
        if (!OMeasurement::g_measurement_db->WriteWaterPrice(data.measurement_id, *measurement)) return false;
    }
    // The invitation has served. (Removing the block puts it back: it is in the journal.)
    if (!OMeasurement::g_measurement_db->MarkInviteUsed(seat->invite_id)) {
        LogPrintf("O Validation: Failed to mark the invitation to validate used\n");
        return false;
    }
    LogPrintf("O Validation: %s validated by %s: %s\n", data.measurement_id.GetHex().c_str(), HexStr(validator).c_str(),
              data.validation_result ? "yes" : "no");
    return true;
}

bool ProcessMeasurementInvite(
    const OTransactions::CMeasurementInviteData& data,
    const CTransaction& tx,
    int height,
    int64_t block_time)
{
    // Basic validation
    if (!data.IsValid()) {
        LogPrintf("O Validation: Invalid measurement invitation data\n");
        return false;
    }
    
    // Check if invited user is verified
    if (!IsMeasurerVerified(data.invited_user.GetPubKey(), block_time)) {
        LogPrintf("O Validation: Invited user not verified in BrightID database\n");
        return false;
    }
    
    // TODO: Validate system signature
    // if (!ValidateSystemSignature(data)) {
    //     LogPrintf("O Validation: Invalid system signature on invitation\n");
    //     return false;
    // }
    
    // Store invitation in measurement database
    if (!OMeasurement::g_measurement_db) {
        LogPrintf("O Validation: Measurement database not initialized\n");
        return false;
    }
    
    // Check if invitation already exists (prevent duplicates)
    auto existing = OMeasurement::g_measurement_db->ReadInvite(data.invite_id);
    if (existing.has_value()) {
        LogPrintf("O Validation: Invitation %s already exists, skipping\n",
                 data.invite_id.GetHex().c_str());
        return true;  // Not an error, just redundant
    }
    
    // Convert to OMeasurement::MeasurementInvite structure
    OMeasurement::MeasurementInvite invite;
    invite.invite_id = data.invite_id;
    invite.invited_user = data.invited_user.GetPubKey();
    
    // Convert measurement type
    if (data.measurement_type == 0x02) {
        invite.type = OMeasurement::MeasurementType::WATER_PRICE;
    } else if (data.measurement_type == 0x03) {
        invite.type = OMeasurement::MeasurementType::EXCHANGE_RATE;
    } else if (data.measurement_type == OTransactions::INVITE_KIND_VALIDATE_WATER_OFFLINE) {
        invite.type = OMeasurement::MeasurementType::WATER_PRICE_OFFLINE_VALIDATION;
    } else if (data.measurement_type == OTransactions::INVITE_KIND_VALIDATE_WATER_ONLINE) {
        invite.type = OMeasurement::MeasurementType::ONLINE_WATER_PRICE_VALIDATION;
    } else if (data.measurement_type == OTransactions::INVITE_KIND_VALIDATE_RATE_ONLINE) {
        invite.type = OMeasurement::MeasurementType::ONLINE_EXCHANGE_VALIDATION;
    } else {
        LogPrintf("O Validation: Invalid measurement type in invitation: %d\n",
                 static_cast<int>(data.measurement_type));
        return false;
    }
    
    // An invitation to validate names its measurement: the seat is kept with it.
    invite.measurement_id = data.measurement_id;
    invite.currency_code = data.currency_code;
    // Dated by the block that carries it, not by what its sender wrote: the
    // time to answer runs from here, the same on every node. An invitation may
    // say it ends sooner than the rule allows; it does not get longer.
    invite.created_at = block_time;
    invite.expires_at = std::min(data.expires_at, block_time + OMeasurement::InvitationAnswerSeconds(data.measurement_type));
    invite.is_used = false;
    invite.is_expired = (data.expires_at < block_time);
    invite.block_height = height;
    
    // Store invitation
    OJournalInvite(data.invite_id);
    if (!OMeasurement::g_measurement_db->WriteInvite(data.invite_id, invite)) {
        LogPrintf("O Validation: Failed to write invitation to database\n");
        return false;
    }
    
    LogPrintf("O Validation: Measurement invitation stored: %s for user %s (%s) at height %d\n",
             data.invite_id.GetHex().c_str(),
             HexStr(data.invited_user.GetPubKey()).c_str(),
             data.currency_code.c_str(),
             height);
    
    return true;
}

} // namespace OConsensus

