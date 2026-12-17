// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <consensus/stabilization_mining.h>
#include <consensus/o_coinbase_mint.h>
#include <consensus/currency_lifecycle.h>
#include <consensus/currency_disappearance_handling.h>
#include <consensus/o_block_undo.h>
#include <consensus/o_brightid_db.h>
#include <measurement/measurement_system.h>
#include <addresstype.h>
#include <hash.h>
#include <logging.h>
#include <random.h>
#include <streams.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <span>
#include <set>

namespace OConsensus {

bool StabilizationMining::IsCurrencyStable(const std::string& currency) const {
    auto it = m_currency_status.find(currency);
    return (it == m_currency_status.end()) ? true : it->second.IsStable();
}

void StabilizationMining::UpdateStabilityStatus(const std::string& currency,
                                                double expected_price, double observed_price,
                                                double exchange_rate, int64_t block_time, int height) {
    // Issue #5: note the earlier value in the journal of the block being
    // connected (nothing is noted outside a block), then change, then store.
    OJournalCurrencyStatus(currency);
    auto& info = m_currency_status[currency];
    info.currency_code = currency;
    info.expected_water_price = expected_price;
    info.observed_water_price = observed_price;
    info.observed_exchange_rate = exchange_rate;
    info.last_check_height = height;
    info.last_check_time = block_time;
    info.stability_ratio = CalculateStabilityRatio(expected_price, observed_price);
    
    if (info.stability_ratio > StabilizationConfig::STABILITY_THRESHOLD) {
        if (info.status != StabilityStatus::UNSTABLE) {
            info.unstable_since_height = height;
            info.unstable_since_time = block_time;
            info.status = StabilityStatus::UNSTABLE;
            LogPrintf("O Stabilization: Currency %s became UNSTABLE (deviation: %.2f%%)\n",
                     currency, info.stability_ratio * 100);
        }
    } else {
        if (info.status == StabilityStatus::UNSTABLE) {
            LogPrintf("O Stabilization: Currency %s became STABLE again\n", currency);
        }
        info.status = StabilityStatus::STABLE;
        info.unstable_since_height = 0;
        info.unstable_since_time = 0;
    }
    StoreStabilityStatus(currency);
}

bool StabilizationMining::StoreStabilityStatus(const std::string& currency) const {
    if (!g_brightid_db) return false;
    const auto it = m_currency_status.find(currency);
    if (it == m_currency_status.end()) return g_brightid_db->EraseCurrencyStatus(currency);
    DataStream ss{};
    ss << it->second;
    std::vector<unsigned char> bytes(ss.size());
    if (!bytes.empty()) std::memcpy(bytes.data(), ss.data(), ss.size());
    if (!g_brightid_db->WriteCurrencyStatus(currency, bytes)) {
        LogPrintf("O Stabilization: failed to store the state of %s\n", currency);
        return false;
    }
    return true;
}

int StabilizationMining::LoadFromDisk() {
    if (!g_brightid_db) return -1;
    m_currency_status.clear();
    for (const auto& [currency, bytes] : g_brightid_db->ListCurrencyStatus()) {
        try {
            DataStream ss{std::span<const unsigned char>{bytes}};
            CurrencyStabilityInfo info;
            ss >> info;
            m_currency_status[currency] = info;
        } catch (const std::exception& e) {
            LogPrintf("O Stabilization: cannot read the stored state of %s: %s\n", currency, e.what());
        }
    }
    return static_cast<int>(m_currency_status.size());
}

bool StabilizationMining::RestoreStabilityStatus(const std::string& currency,
                                                 const std::optional<CurrencyStabilityInfo>& earlier) {
    if (earlier.has_value()) {
        m_currency_status[currency] = *earlier;
    } else {
        m_currency_status.erase(currency);
    }
    return StoreStabilityStatus(currency);
}

std::optional<CurrencyStabilityInfo> StabilizationMining::GetStabilityStatus(
    const std::string& currency) const {
    auto it = m_currency_status.find(currency);
    return (it == m_currency_status.end()) ? std::nullopt : std::make_optional(it->second);
}

std::vector<std::string> StabilizationMining::GetUnstableCurrencies() const {
    std::vector<std::string> unstable;
    for (const auto& [currency, info] : m_currency_status) {
        if (info.IsUnstable()) unstable.push_back(currency);
    }
    return unstable;
}

std::vector<std::string> StabilizationMining::GetStableCurrencies() const {
    std::vector<std::string> stable;
    for (const auto& [currency, info] : m_currency_status) {
        if (info.IsStable()) stable.push_back(currency);
    }
    return stable;
}

bool StabilizationMining::IsCurrencyInactive(const std::string& currency, int height) const {
    auto it = m_currency_status.find(currency);
    return (it != m_currency_status.end()) && 
           (it->second.IsInactive() || 
            (height - it->second.last_check_height > StabilizationConfig::INACTIVE_TIME_RANGE));
}

void StabilizationMining::MarkCurrencyInactive(const std::string& currency, int height) {
    OJournalCurrencyStatus(currency);
    auto& info = m_currency_status[currency];
    info.currency_code = currency;
    info.status = StabilityStatus::INACTIVE;
    info.last_check_height = height;
    StoreStabilityStatus(currency);
    LogPrintf("O Stabilization: Currency %s marked as INACTIVE\n", currency);
}

void StabilizationMining::MarkAverageNotCalculated(const std::string& currency) {
    const auto it{m_currency_status.find(currency)};
    if (it == m_currency_status.end() || !(it->second.IsStable() || it->second.IsUnstable())) return;
    OJournalCurrencyStatus(currency);
    it->second.status = StabilityStatus::UNKNOWN;
    it->second.unstable_since_height = 0;
    it->second.unstable_since_time = 0;
    StoreStabilityStatus(currency);
    LogPrintf("O Stabilization: the average of %s cannot be calculated (too few new measurements): neither stable nor unstable\n", currency);
}

CAmount StabilizationMining::CalculateStabilizationCoins(const CBlock& block, int height) {
    CAmount total_coins = 0;
    for (const auto& currency : GetUnstableCurrencies()) {
        auto info = GetStabilityStatus(currency);
        if (info.has_value() && MeetsInstabilityThreshold(info.value())) {
            const CAmount coins{CalculateCoinsForCurrency(currency, block, height)};
            total_coins = coins > MAX_BLOCK_MINT - total_coins ? MAX_BLOCK_MINT : total_coins + coins;
        }
    }
    return total_coins;
}

CAmount StabilizationMining::CalculateCoinsForCurrency(const std::string& currency,
                                                       const CBlock& block, int height) const {
    return CalculateVolumeDifference(currency, block);
}

CAmount StabilizationMining::CalculateVolumeDifference(const std::string& currency,
                                                       const CBlock& block) const {
    auto info = GetStabilityStatus(currency);
    if (!info.has_value()) return 0;

    // Rule (decided 12 December 2026): the coins created for an unstable
    // currency are the gap between its theoretical rate (the water price) and
    // its measured rate, multiplied by the transaction volume of that currency.
    // The further the currency drifts, the more is created.
    //
    //   coins = volume x |theoretical - measured| / theoretical
    //
    // The gap is taken relative to the theoretical rate so that the result is
    // an amount of coins. No other factor enters.
    CAmount transaction_volume = GetTransactionVolumeInCurrency(currency, block);
    double exchange_rate_deviation = CalculateExchangeRateDeviation(currency);

    CAmount stabilization_coins = MintForGap(transaction_volume, exchange_rate_deviation);

    LogPrintf("O Stabilization: Currency %s, Volume %d, Deviation %.3f, Coins %d\n",
              currency.c_str(), transaction_volume, exchange_rate_deviation, stabilization_coins);

    return stabilization_coins;
}

std::vector<CPubKey> StabilizationMining::SelectRewardRecipients(
    int count, const std::string& exclude_currency, const uint256& seed) const {
    std::vector<CPubKey> all_recipients;
    std::vector<std::string> stable = GetStableCurrencies();
    
    stable.erase(std::remove(stable.begin(), stable.end(), exclude_currency), stable.end());
    
    for (const auto& currency : stable) {
        auto currency_users = GetUsersByCurrency(currency);
        all_recipients.insert(all_recipients.end(), currency_users.begin(), currency_users.end());
    }
    
    return RandomSample(all_recipients, std::min(count, (int)all_recipients.size()), seed);
}

std::vector<CPubKey> StabilizationMining::SelectRecipientsFromCurrency(
    int count, const std::string& currency, const uint256& seed) const {
    auto users = GetUsersByCurrency(currency);
    return RandomSample(users, std::min(count, (int)users.size()), seed);
}

std::vector<CPubKey> StabilizationMining::GetUsersByCurrency(const std::string& currency) const {
    // Query BrightID database for users with this birth currency
    if (!g_brightid_db) {
        LogPrintf("O Stabilization: BrightID database not initialized\n");
        return std::vector<CPubKey>();
    }
    
    // Birth currency is stored in context_id as "COUNTRY:CURRENCY"
    // We need to find users with matching currency (e.g., "OUSD", "OEUR", "OMXN")
    std::vector<CPubKey> users = g_brightid_db->FindUsersByBirthCurrency(currency);
    
    LogPrintf("O Stabilization: Found %d users with birth currency %s for reward selection\n",
             static_cast<int>(users.size()), currency.c_str());
    
    return users;
}

int StabilizationMining::CalculateOptimalRecipientCount(CAmount total_coins) const {
    // Calculate optimal number of recipients based on total stabilization coins
    // Goal: Many recipients with smaller amounts (max 100 O each)
    
    // Base calculation: 1 recipient per 100 O (1.00 OUSD) to ensure many recipients
    int base_recipients = static_cast<int>(std::min<CAmount>(total_coins / 100, 50000)); // the amount has no limit: bound it before narrowing
    
    // Apply reasonable bounds
    int min_recipients = 10;   // At least 10 recipients (minimum distribution)
    int max_recipients = 50000; // At most 50,000 recipients (safety limit)
    
    int optimal_count = std::max(min_recipients, std::min(base_recipients, max_recipients));
    
    LogPrintf("O Stabilization: Total coins %d, calculated %d recipients (target: many small rewards)\n", 
              total_coins, optimal_count);
    
    return optimal_count;
}

CAmount StabilizationMining::GetTransactionVolumeInCurrency(const std::string& currency, const CBlock& block) const {
    // TODO: Implement actual transaction volume calculation
    // This should sum up all transaction values in the specified currency
    
    // A coin counts once per block: an output that another transaction of the
    // same block spends is not counted, the outputs of that transaction are.
    // Otherwise the same coins sent to oneself through a chain of transactions
    // would be counted once per hop, and the mint with them. What is counted
    // is what the block's transactions leave behind. (The same coins moved
    // once in every block are still counted in every block.)
    std::set<COutPoint> spent_in_block;
    for (const auto& tx : block.vtx) {
        if (tx->IsCoinBase()) continue;
        for (const CTxIn& in : tx->vin) spent_in_block.insert(in.prevout);
    }

    CAmount total_volume = 0;
    for (const auto& tx : block.vtx) {
        // TODO: Parse transaction outputs and sum values in the specified currency
        // For now, use a placeholder calculation
        if (tx->IsCoinBase()) {
            // Issue #16: the mint the block carries is not a transaction of its
            // users. Leaving it out also makes the amount the same before the
            // miner adds the mint and after, which a second node needs to
            // recompute it. (The miner's own reward still counts: issue #8.)
            const CoinbaseMint mint{ReadCoinbaseMint(tx->vout)};
            total_volume += mint.well_formed ? mint.miner_value : tx->GetValueOut();
            continue;
        }
        const Txid txid{tx->GetHash()};
        for (uint32_t n = 0; n < tx->vout.size(); ++n) {
            if (spent_in_block.count(COutPoint{txid, n})) continue;
            total_volume += tx->vout[n].nValue;  // This is Bitcoin's total, need currency-specific calculation
        }
    }
    
    // Placeholder: assume 10% of Bitcoin volume is in this currency
    // In real implementation, this would be currency-specific
    return total_volume / 10;
}

double StabilizationMining::CalculateExchangeRateDeviation(const std::string& currency) const {
    // The gap between the theoretical rate (the water price) and the measured
    // rate, relative to the theoretical rate: |theoretical - measured| / theoretical.
    // UpdateStabilityStatus computes it and stores it as stability_ratio.
    // 0 = on the reference; it grows without limit as the currency drifts.
    auto info = GetStabilityStatus(currency);
    if (!info.has_value()) return 0.0;
    return info->stability_ratio;
}

std::vector<CTransaction> StabilizationMining::CreateStabilizationTransactions(
    const CBlock& block, int height, std::vector<StabilizationTransaction>* records) {
    std::vector<CTransaction> stab_txs;
    CAmount total_coins = CalculateStabilizationCoins(block, height);
    
    if (total_coins == 0) return stab_txs;
    
    // Issue #16: the mint travels in the block, so its payments must fit in it.
    // The number of payments of one block is limited (MINT_OUTPUTS_PER_BLOCK)
    // and shared equally between the currencies that cause a mint in this
    // block. The amounts are not limited: the formula is paid in full.
    int minting_currencies = 0;
    for (const auto& currency : GetUnstableCurrencies()) {
        auto info = GetStabilityStatus(currency);
        if (!info.has_value() || !MeetsInstabilityThreshold(info.value())) continue;
        if (CalculateCoinsForCurrency(currency, block, height) == 0) continue;
        ++minting_currencies;
    }
    minting_currencies = std::min(minting_currencies, MINT_GROUPS_PER_BLOCK);
    const int recipients_per_currency = minting_currencies > 0 ? std::max(1, MINT_OUTPUTS_PER_BLOCK / minting_currencies) : 0;
    
    for (const auto& currency : GetUnstableCurrencies()) {
        if (static_cast<int>(stab_txs.size()) >= MINT_GROUPS_PER_BLOCK) break;
        auto info = GetStabilityStatus(currency);
        if (!info.has_value() || !MeetsInstabilityThreshold(info.value())) continue;
        
        CAmount currency_coins = CalculateCoinsForCurrency(currency, block, height);
        if (currency_coins == 0) continue;
        // No limit on the amount (decided 13 December 2026) but what the block
        // can carry, MAX_BLOCK_MINT, shared equally between the currencies
        // that cause a mint in this block.
        currency_coins = std::min(currency_coins, MAX_BLOCK_MINT / minting_currencies);
        
        // Calculate number of recipients based on economic need
        // More recipients for larger stabilization amounts
        int recipient_count = std::min(CalculateOptimalRecipientCount(currency_coins), recipients_per_currency);
        // A payment holds at most MAX_MONEY, so `full_payments` of that size
        // are needed whoever receives them, and each recipient adds at most
        // one more. The recipients are as many as still fit in this
        // currency's part of the block, one at least.
        const int full_payments{static_cast<int>(currency_coins / MAX_MONEY)};
        recipient_count = std::max(1, std::min(recipient_count, recipients_per_currency - full_payments));
        // Deterministic, consensus-derived seed: every node must draw the SAME
        // recipients or the regenerated stabilization txs won't match.
        HashWriter seed_hasher{};
        seed_hasher << block.hashPrevBlock << currency << height;
        const uint256 selection_seed = seed_hasher.GetSHA256();
        auto recipients = SelectRewardRecipients(recipient_count, currency, selection_seed);
        if (recipients.empty()) continue;
        
        // Pay the formula (decided 12 December 2026): the whole amount, no
        // minimum or maximum per recipient, nothing dropped by the division.
        const std::vector<CAmount> shares = SplitMint(currency_coins, recipients.size());
        if (shares.empty()) continue;
        recipients.resize(shares.size()); // fewer units than recipients: the first ones drawn are paid
        
        CMutableTransaction mtx;
        mtx.version = 2;
        
        // Create stabilization reward transaction
        // NOTE: Currently using legacy CTxOut, but currency field indicates this reward
        // should be paid in the unstable currency (e.g., stabilizing OEUR → pay in OEUR).
        // When multi-currency transactions are fully integrated, this should use
        // CMultiCurrencyTxOut with the appropriate currency_id.
        for (size_t i = 0; i < recipients.size(); ++i) {
            const CScript reward_script = GetScriptForDestination(PKHash(recipients[i]));
            // A share above MAX_MONEY: several payments to the same recipient.
            CAmount left{shares[i]};
            while (left > MAX_MONEY) {
                mtx.vout.emplace_back(MAX_MONEY, reward_script);
                left -= MAX_MONEY;
            }
            mtx.vout.emplace_back(left, reward_script);
        }
        
        CTransaction tx(mtx);
        stab_txs.push_back(tx);
        
        StabilizationTransaction stab_record;
        stab_record.tx_id = tx.GetHash();
        stab_record.unstable_currency = currency;  // This is the O currency being stabilized (e.g., "OEUR")
        stab_record.coins_created = currency_coins;
        stab_record.recipients = recipients;
        stab_record.block_height = height;
        stab_record.timestamp = 0; // dated by RecordBlockStabilization, with the block's time
        stab_record.deviation_ratio = info->stability_ratio;
        // Nothing is recorded here: this runs for templates and for blocks that
        // are only checked. See RecordBlockStabilization.
        if (records) records->push_back(stab_record);
        
        LogPrintf("O Stabilization: Created stabilization transaction - "
                  "Currency: %s, Total: %d, Recipients: %d\n",
                  currency.c_str(), currency_coins, static_cast<int>(recipients.size()));
    }
    
    return stab_txs;
}

std::vector<CTxOut> StabilizationMining::ExpectedMintOutputs(const CBlock& block, int height) {
    std::vector<StabilizationTransaction> records;
    const std::vector<CTransaction> payments = CreateStabilizationTransactions(block, height, &records);
    std::vector<std::pair<std::string, std::vector<CTxOut>>> by_currency;
    for (size_t i = 0; i < payments.size() && i < records.size(); ++i) {
        by_currency.emplace_back(records[i].unstable_currency, payments[i].vout);
    }
    return BuildMintOutputs(by_currency);
}

//! The history holds one record per currency and per block; a block's records
//! all name the same transaction (its reward transaction).
static uint256 HistoryKey(const StabilizationTransaction& record) {
    HashWriter hasher{};
    hasher << record.tx_id << record.unstable_currency;
    return hasher.GetSHA256();
}

void StabilizationMining::RecordBlockStabilization(const uint256& block_hash, const CBlock& block, int height, int64_t block_time) {
    if (m_block_stabilization.count(block_hash)) return; // once per block
    if (!ShouldTriggerStabilization(block, height)) return;
    std::vector<StabilizationTransaction> records;
    CreateStabilizationTransactions(block, height, &records);
    if (records.empty()) return;
    for (auto& record : records) {
        record.timestamp = block_time;
        // The transaction that carries the payment: the block's reward transaction.
        if (!block.vtx.empty() && block.vtx[0]) record.tx_id = block.vtx[0]->GetHash();
        RecordStabilizationTransaction(record);
    }
    m_block_stabilization.emplace(block_hash, std::move(records));
}

void StabilizationMining::ForgetBlockStabilization(const uint256& block_hash) {
    const auto it = m_block_stabilization.find(block_hash);
    if (it == m_block_stabilization.end()) return;
    for (const auto& record : it->second) {
        m_stats.total_coins_created -= record.coins_created;
        m_stats.total_transactions--;
        m_stats.total_recipients -= record.recipients.size();
        const auto tx_it = m_stabilization_txs.find(HistoryKey(record));
        if (tx_it != m_stabilization_txs.end() && tx_it->second.block_height == record.block_height) {
            m_stabilization_txs.erase(tx_it);
        }
    }
    m_block_stabilization.erase(it);
}

void StabilizationMining::RecordStabilizationTransaction(const StabilizationTransaction& tx) {
    m_stabilization_txs[HistoryKey(tx)] = tx;
    m_stats.total_coins_created += tx.coins_created;
    m_stats.total_transactions++;
    m_stats.total_recipients += tx.recipients.size();
}

std::vector<StabilizationTransaction> StabilizationMining::GetStabilizationHistory(
    const std::string& currency, int start_height, int end_height) const {
    std::vector<StabilizationTransaction> history;
    for (const auto& [tx_id, tx] : m_stabilization_txs) {
        if (tx.unstable_currency == currency && tx.block_height >= start_height && 
            tx.block_height <= end_height) {
            history.push_back(tx);
        }
    }
    return history;
}

CAmount StabilizationMining::GetTotalCoinsCreated(const std::string& currency) const {
    CAmount total = 0;
    for (const auto& [tx_id, tx] : m_stabilization_txs) {
        if (tx.unstable_currency == currency) total += tx.coins_created;
    }
    return total;
}

std::map<std::string, CurrencyStabilityInfo> StabilizationMining::GetAllStabilityStatus() const {
    return m_currency_status;
}

StabilizationMining::StabilizationStats StabilizationMining::GetStatistics() const {
    StabilizationStats stats;
    stats.total_unstable_currencies = stats.total_stable_currencies = stats.total_inactive_currencies = 0;
    
    for (const auto& [currency, info] : m_currency_status) {
        if (info.IsStable()) stats.total_stable_currencies++;
        else if (info.IsUnstable()) stats.total_unstable_currencies++;
        else if (info.IsInactive()) stats.total_inactive_currencies++;
    }
    
    stats.total_coins_created = m_stats.total_coins_created;
    stats.total_transactions = m_stats.total_transactions;
    stats.total_recipients = m_stats.total_recipients;
    return stats;
}

void StabilizationMining::ReEvaluateAllCurrencies(int height, int64_t block_time) {
    for (auto& [currency, info] : m_currency_status) {
        double avg_water_price = GetAverageWaterPrice(currency, 30);
        double avg_exchange_rate = GetAverageExchangeRate(currency, "O", 7);
        if (avg_water_price > 0 && avg_exchange_rate > 0) {
            UpdateStabilityStatus(currency, 1.0, avg_water_price, avg_exchange_rate, block_time, height);
        }
    }
}

void StabilizationMining::PruneOldData(int cutoff_height) {
    int pruned = 0;
    for (auto it = m_stabilization_txs.begin(); it != m_stabilization_txs.end();) {
        if (it->second.block_height < cutoff_height) {
            it = m_stabilization_txs.erase(it);
            pruned++;
        } else ++it;
    }
    if (pruned > 0) LogPrintf("O Stabilization: Pruned %d old transactions\n", pruned);
}

double StabilizationMining::CalculateStabilityRatio(double expected, double observed) const {
    return (expected == 0) ? 0.0 : std::abs(expected - observed) / expected;
}

bool StabilizationMining::MeetsInstabilityThreshold(const CurrencyStabilityInfo& info) const {
    return IsMintDue(info);
}

std::vector<CPubKey> StabilizationMining::RandomSample(const std::vector<CPubKey>& users, int count, const uint256& seed) const {
    if (users.empty() || count <= 0) return {};
    std::vector<CPubKey> sample = users;
    
    // CONSENSUS-CRITICAL DETERMINISM:
    // 1. Canonically sort candidates so the starting order is identical on every
    //    node regardless of how the candidate set was assembled.
    // 2. Seed the RNG from consensus data (prev block hash + currency + height,
    //    hashed by the caller) so every node draws the same recipients.
    // An unseeded FastRandomContext here would make each node pick different
    // recipients, forking the chain as soon as more than one node mines.
    std::sort(sample.begin(), sample.end(),
              [](const CPubKey& a, const CPubKey& b) {
                  return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end());
              });
    
    FastRandomContext rng(seed);
    for (size_t i = sample.size() - 1; i > 0; --i) {
        std::swap(sample[i], sample[rng.randrange(i + 1)]);
    }
    
    if (sample.size() > static_cast<size_t>(count)) sample.resize(count);
    return sample;
}

double StabilizationMining::GetAverageWaterPrice(const std::string& currency, int days) const {
    auto avg = OMeasurement::g_measurement_system.GetAverageWaterPrice(currency, days);
    return avg.value_or(0.0);
}

double StabilizationMining::GetAverageExchangeRate(const std::string& from, const std::string& to, int days) const {
    auto avg = OMeasurement::g_measurement_system.GetAverageExchangeRate(from, to, days);
    return avg.value_or(0.0);
}

bool ShouldTriggerStabilization(const CBlock& block, int height) {
    for (const auto& currency : g_stabilization_mining.GetUnstableCurrencies()) {
        auto info = g_stabilization_mining.GetStabilityStatus(currency);
        if (info.has_value() && IsMintDue(*info)) return true;
    }
    return false;
}

CAmount CalculateExpectedStabilization(const CBlock& block, int height) {
    return g_stabilization_mining.CalculateStabilizationCoins(block, height);
}

// ===== O_ONLY Currency Stability Integration =====

bool IsOOnlyCurrencyUnstable(const std::string& currency) {
    if (!g_currency_lifecycle_manager.IsOOnlyCurrency(currency)) {
        return false;
    }
    
    // Check if O_ONLY currency needs emergency stabilization
    return g_currency_disappearance_handler.IsEmergencyStabilizationNeeded(currency);
}

CAmount GetOOnlyStabilizationAmount(const std::string& currency, CAmount transaction_volume) {
    if (!IsOOnlyCurrencyUnstable(currency)) {
        return 0;
    }
    
    return g_currency_disappearance_handler.GetEmergencyStabilizationAmount(currency, transaction_volume);
}

std::vector<std::string> GetUnstableOOnlyCurrencies() {
    std::vector<std::string> unstable_currencies;
    
    // Get all O_ONLY currencies and check their stability
    auto all_currencies = g_currency_lifecycle_manager.GetAllCurrencyInfo();
    for (const auto& currency_info : all_currencies) {
        if (currency_info.IsOOnly() && IsOOnlyCurrencyUnstable(currency_info.currency_code)) {
            unstable_currencies.push_back(currency_info.currency_code);
        }
    }
    
    return unstable_currencies;
}

} // namespace OConsensus
