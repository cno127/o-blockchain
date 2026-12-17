// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_STABILIZATION_MINING_H
#define BITCOIN_CONSENSUS_STABILIZATION_MINING_H

#include <consensus/amount.h>
#include <consensus/o_stability.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <uint256.h>
#include <serialize.h>
#include <util/serfloat.h>

#include <map>
#include <string>
#include <vector>
#include <optional>

namespace OConsensus {

/** Currency Stability Status */
enum class StabilityStatus : uint8_t {
    STABLE = 0,
    UNSTABLE = 1,
    INACTIVE = 2,
    UNKNOWN = 3   //!< Neither: the average cannot be calculated (too few new measurements), or was never
};

/** Currency Stability Information */
struct CurrencyStabilityInfo {
    std::string currency_code;
    double expected_water_price;     // Expected price based on O coin definition (1 liter = 1 O)
    double observed_water_price;     // Observed price from measurements
    double observed_exchange_rate;   // Exchange rate with O coin or reference currency
    double stability_ratio;          // |expected - observed| / expected
    StabilityStatus status;
    int64_t unstable_since_height;   // Block height when became unstable (0 if stable)
    int64_t last_check_height;       // Last block height checked
    int64_t measurement_count;       // Number of measurements used
    int64_t unstable_since_time;     // Time of the block that found it unstable (0 if stable)
    int64_t last_check_time;         // Time of the last block that checked it
    
    CurrencyStabilityInfo()
        : currency_code(), expected_water_price(1.0), observed_water_price(0.0),
          observed_exchange_rate(0.0), stability_ratio(0.0), 
          status(StabilityStatus::UNKNOWN), unstable_since_height(0),
          last_check_height(0), measurement_count(0),
          unstable_since_time(0), last_check_time(0) {}
    
    SERIALIZE_METHODS(CurrencyStabilityInfo, obj) {
        // The four values are floating point (issue #6). Each is stored as its
        // 64 bits, so what is read back is exactly what was written.
        uint64_t expected{0}, observed{0}, rate{0}, ratio{0};
        uint8_t status_val = static_cast<uint8_t>(obj.status);
        SER_WRITE(obj, expected = EncodeDouble(obj.expected_water_price));
        SER_WRITE(obj, observed = EncodeDouble(obj.observed_water_price));
        SER_WRITE(obj, rate = EncodeDouble(obj.observed_exchange_rate));
        SER_WRITE(obj, ratio = EncodeDouble(obj.stability_ratio));
        READWRITE(obj.currency_code, expected, observed, rate, ratio, status_val,
                  obj.unstable_since_height, obj.last_check_height, obj.measurement_count,
                  obj.unstable_since_time, obj.last_check_time);
        SER_READ(obj, obj.expected_water_price = DecodeDouble(expected));
        SER_READ(obj, obj.observed_water_price = DecodeDouble(observed));
        SER_READ(obj, obj.observed_exchange_rate = DecodeDouble(rate));
        SER_READ(obj, obj.stability_ratio = DecodeDouble(ratio));
        SER_READ(obj, obj.status = static_cast<StabilityStatus>(status_val));
    }
    
    bool IsStable() const { return status == StabilityStatus::STABLE; }
    bool IsUnstable() const { return status == StabilityStatus::UNSTABLE; }
    bool IsInactive() const { return status == StabilityStatus::INACTIVE; }
};

/** Stabilization Mining Configuration */
namespace StabilizationConfig {
    // STABILITY_THRESHOLD (5%) is in consensus/o_stability.h
    // How long a currency must have been unstable before it is minted: 24
    // hours, counted by the time of the blocks (decided 15 December 2026).
    // It was 144 blocks, whatever time they took.
    static constexpr int64_t UNSTABLE_SECONDS = 24 * 60 * 60;
    static constexpr int INACTIVE_TIME_RANGE = 144 * 30;       // ~30 days without exchange rates
    // An average is calculated again only with enough NEW values: this many
    // water prices and this many exchange rates dated in the
    // NEW_MEASUREMENTS_SECONDS that end at the block (decided 16 December
    // 2026). An average over very few values, or over no new one, means
    // nothing. Otherwise the currency is neither stable nor unstable: nothing
    // is created for it, and its users receive nothing.
    static constexpr int MIN_NEW_MEASUREMENTS = 10;
    static constexpr int64_t NEW_MEASUREMENTS_SECONDS = 24 * 60 * 60;
    // No minimum and no maximum per recipient: the mint pays the formula (12 December 2026).
    // Note: No MAX_RECIPIENTS_PER_BLOCK - recipients determined by economic need
}

/** Whether a mint is due for a currency: it is unstable, and the last block
 *  that checked it is dated at least UNSTABLE_SECONDS after the block that
 *  found it unstable. Both times are block times kept in the record, so every
 *  node answers the same from the state the block before left. A block that
 *  cannot calculate the average of the currency (too few new measurements)
 *  marks it as neither stable nor unstable, so the wait starts again when the
 *  average comes back. */
inline bool IsMintDue(const CurrencyStabilityInfo& info)
{
    return info.IsUnstable() && info.last_check_time - info.unstable_since_time >= StabilizationConfig::UNSTABLE_SECONDS;
}

/** Stabilization Transaction Record */
struct StabilizationTransaction {
    uint256 tx_id;
    std::string unstable_currency;
    CAmount coins_created;
    std::vector<CPubKey> recipients;
    int block_height;
    int64_t timestamp;
    double deviation_ratio;
    
    StabilizationTransaction()
        : tx_id(), unstable_currency(), coins_created(0), block_height(0),
          timestamp(0), deviation_ratio(0.0) {}
    
    SERIALIZE_METHODS(StabilizationTransaction, obj) {
        READWRITE(obj.tx_id, obj.unstable_currency, obj.coins_created, obj.recipients,
                  obj.block_height, obj.timestamp, obj.deviation_ratio);
    }
};

/** Stabilization Mining Manager */
class StabilizationMining {
public:
    StabilizationMining();
    
    // ===== Currency Stability Detection =====
    
    /** Check if a currency is stable */
    bool IsCurrencyStable(const std::string& currency) const;
    
    /** Update currency stability status */
    void UpdateStabilityStatus(const std::string& currency, 
                               double expected_price,
                               double observed_price,
                               double exchange_rate,
                               int64_t block_time,
                               int height);
    
    /** Get stability status for a currency */
    std::optional<CurrencyStabilityInfo> GetStabilityStatus(const std::string& currency) const;

    // ===== Stored state (issue #5) =====
    // Every write of a currency's state (UpdateStabilityStatus,
    // MarkCurrencyInactive) is noted in the journal of the block being
    // connected (consensus/o_block_undo.h) and stored in the identity database.

    /** Read the stored state into memory, replacing what is there. Called at
     *  start. Returns the number of currencies read, -1 without a database. */
    int LoadFromDisk();

    /** Put one currency's state back to an earlier value, or remove it
     *  (nullopt), in memory and in the database. Used when a block is removed. */
    bool RestoreStabilityStatus(const std::string& currency, const std::optional<CurrencyStabilityInfo>& earlier);

    /** Forget the state held in memory; the stored state is untouched (tests: a restart). */
    void ClearMemoryForTest() { m_currency_status.clear(); m_stabilization_txs.clear(); m_block_stabilization.clear(); m_stats = InternalStats{}; }
    
    /** Get all unstable currencies */
    std::vector<std::string> GetUnstableCurrencies() const;
    
    /** Get all stable currencies */
    std::vector<std::string> GetStableCurrencies() const;
    
    /** Check if currency is inactive (no exchange rate data) */
    bool IsCurrencyInactive(const std::string& currency, int height) const;
    
    /** Mark currency as inactive */
    void MarkCurrencyInactive(const std::string& currency, int height);

    /** The average of the currency cannot be calculated at this block: too few
     *  new measurements. A currency that was stable or unstable becomes
     *  neither (UNKNOWN): it is not minted, and its users are not among the
     *  recipients of a mint. The record keeps the last calculated values.
     *  Nothing is written for a currency already marked, or never judged. */
    void MarkAverageNotCalculated(const std::string& currency);
    
    // ===== Stabilization Coin Creation =====
    
    /** Calculate stabilization coins to create for a block */
    CAmount CalculateStabilizationCoins(const CBlock& block, int height);
    
    /** Calculate coins to create for a specific currency's instability */
    CAmount CalculateCoinsForCurrency(const std::string& currency, 
                                      const CBlock& block,
                                      int height) const;
    
    /** Coins for one currency: volume x |theoretical - measured| / theoretical */
    CAmount CalculateVolumeDifference(const std::string& currency,
                                      const CBlock& block) const;
    
    // ===== Recipient Selection =====
    
    /** Select random authenticated users from stable currency regions.
     *  seed MUST be derived from consensus data (e.g. prev block hash + currency + height)
     *  so that every node selects the same recipients. */
    std::vector<CPubKey> SelectRewardRecipients(int count,
                                                const std::string& exclude_currency,
                                                const uint256& seed) const;
    
    /** Select recipients specifically from a stable currency (deterministic, see above) */
    std::vector<CPubKey> SelectRecipientsFromCurrency(int count,
                                                      const std::string& currency,
                                                      const uint256& seed) const;
    
    /** Get users by their birth currency (from user consensus system) */
    std::vector<CPubKey> GetUsersByCurrency(const std::string& currency) const;
    
    // ===== Stabilization Transactions =====
    
    /** The mint a block at this height must carry in its reward transaction
     *  (issue #16): the run of outputs, markers included, in the order every
     *  node computes. Empty when no mint is due. Computes and returns; records
     *  nothing. The mint outputs the block may already carry are not counted
     *  in its transaction volume, so the answer is the same before the miner
     *  adds them and after. */
    std::vector<CTxOut> ExpectedMintOutputs(const CBlock& block, int height);

    /** The payments of a mint, one list per currency that causes one. They are
     *  returned in the form of transactions for historical reasons; no such
     *  transaction is ever put in a block: ExpectedMintOutputs lays their
     *  outputs out for the reward transaction.
     *
     *  Computes and returns; records nothing. It runs for a block template, for
     *  a block that is only being checked, and for a block that may be refused,
     *  any number of times. `records`, when given, receives one record per
     *  transaction (timestamp left at 0). */
    std::vector<CTransaction> CreateStabilizationTransactions(const CBlock& block, int height,
                                                              std::vector<StabilizationTransaction>* records = nullptr);

    /** Keep the history of a block that joined the chain: once per block, dated
     *  with the block's time. Called by OConsensus::ApplyOBlockState, before the
     *  block's own measurements change the state. */
    void RecordBlockStabilization(const uint256& block_hash, const CBlock& block, int height, int64_t block_time);

    /** Remove the history of a block that left the chain. */
    void ForgetBlockStabilization(const uint256& block_hash);
    
    /** Record stabilization transaction */
    void RecordStabilizationTransaction(const StabilizationTransaction& tx);
    
    /** Get stabilization history */
    std::vector<StabilizationTransaction> GetStabilizationHistory(
        const std::string& currency, int start_height, int end_height) const;
    
    /** Get total coins created for a currency */
    CAmount GetTotalCoinsCreated(const std::string& currency) const;
    
    // ===== Statistics =====
    
    /** Get stability statistics */
    std::map<std::string, CurrencyStabilityInfo> GetAllStabilityStatus() const;
    
    /** Get stabilization statistics */
    struct StabilizationStats {
        int64_t total_unstable_currencies;
        int64_t total_stable_currencies;
        int64_t total_inactive_currencies;
        CAmount total_coins_created;
        int64_t total_transactions;
        int64_t total_recipients;
    };
    
    StabilizationStats GetStatistics() const;
    
    /** Re-evaluate all currency stability statuses */
    void ReEvaluateAllCurrencies(int height, int64_t block_time);
    
    /** Prune old stability data */
    void PruneOldData(int cutoff_height);
    
    /** Calculate optimal number of recipients based on stabilization amount */
    int CalculateOptimalRecipientCount(CAmount total_coins) const;
    
    /** Get transaction volume in specific currency */
    CAmount GetTransactionVolumeInCurrency(const std::string& currency, const CBlock& block) const;
    
    /** |theoretical - measured| / theoretical, the stored stability_ratio */
    double CalculateExchangeRateDeviation(const std::string& currency) const;

private:
    // Storage
    std::map<std::string, CurrencyStabilityInfo> m_currency_status;
    std::map<uint256, StabilizationTransaction> m_stabilization_txs;
    //! History kept per block of the chain (block hash -> its records).
    std::map<uint256, std::vector<StabilizationTransaction>> m_block_stabilization;
    
    // Statistics
    struct InternalStats {
        CAmount total_coins_created;
        int64_t total_transactions;
        int64_t total_recipients;
    } m_stats;
    
    // Helper functions
    /** Store the currency's state as it is in memory (issue #5). */
    bool StoreStabilityStatus(const std::string& currency) const;
    double CalculateStabilityRatio(double expected, double observed) const;
    bool MeetsInstabilityThreshold(const CurrencyStabilityInfo& info) const;
    std::vector<CPubKey> RandomSample(const std::vector<CPubKey>& users, int count, const uint256& seed) const;
    
    /** Integration with measurement system */
    double GetAverageWaterPrice(const std::string& currency, int days) const;
    double GetAverageExchangeRate(const std::string& from, const std::string& to, int days) const;
};

/** Global stabilization mining instance */
extern StabilizationMining g_stabilization_mining;

/** Helper functions for validation integration */

/** Check if block should trigger stabilization mining */
bool ShouldTriggerStabilization(const CBlock& block, int height);

/** Calculate expected stabilization amount for block */
CAmount CalculateExpectedStabilization(const CBlock& block, int height);

/** O_ONLY Currency Stability Integration */

/** Check if O_ONLY currency is unstable */
bool IsOOnlyCurrencyUnstable(const std::string& currency);

/** Get stabilization amount for O_ONLY currency */
CAmount GetOOnlyStabilizationAmount(const std::string& currency, CAmount transaction_volume);

/** Get list of unstable O_ONLY currencies */
std::vector<std::string> GetUnstableOOnlyCurrencies();

} // namespace OConsensus

#endif // BITCOIN_CONSENSUS_STABILIZATION_MINING_H
