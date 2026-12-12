// Copyright (c) 2024 The Bitcoin Core developers
// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CONSENSUS_CURRENCY_EXCHANGE_H
#define BITCOIN_CONSENSUS_CURRENCY_EXCHANGE_H

#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <serialize.h>
#include <primitives/transaction.h>
#include <pubkey.h>

/** Currency Exchange Configuration */
namespace ExchangeConfig {
    // Pairs with a fiat currency only. Between two O currencies the rate is
    // fixed by rule and a proposed rate has no margin (see IsRuleRate).
    static constexpr double MAX_RATE_DEVIATION = 0.01;        // 1% maximum deviation from measured rate
    // An exchange transaction carries its rate with six decimals.
    static constexpr int64_t RATE_UNITS = 1000000;
    static constexpr int MIN_CONFIRMATIONS = 1;               // Minimum confirmations for exchange
    static constexpr int64_t MIN_EXCHANGE_AMOUNT = 100;       // 1.00 O minimum exchange amount
    static constexpr int64_t MAX_EXCHANGE_AMOUNT = 100000000; // 1,000,000.00 O maximum exchange amount
    static constexpr int RATE_VALIDITY_HOURS = 24;            // Exchange rate valid for 24 hours
    // Note: No MIN_MEASUREMENTS_FOR_RATE - measurement system guarantees quality through invitation system
    // Days of water-price measurements behind the rate between two O currencies.
    // The same window as the stability check of a currency (measurement_helpers.cpp).
    static constexpr int REFERENCE_WATER_PRICE_DAYS = 7;
}

/**
 * The rate between two O currencies (rule decided 12 December 2026).
 *
 * It is the ratio of the two measured water prices, each in its own fiat
 * currency, and nothing else: no fiat exchange rate enters.
 *
 *   1 O_from = (to_water_price / from_water_price) O_to
 *
 * Example: water at 1.50 dollars and at 15 pesos gives 1 OUSD = 10 OMXN.
 * Both prices must be on the same scale (hundredths of the fiat unit, say).
 * Returns 0 when a price is missing or not positive.
 */
double WaterPriceParityRate(double from_water_price, double to_water_price);

/** Is `proposed` the rate the rule gives? (decided 12 December 2026: the rate
 *  between two O currencies is fixed by rule, so there is no margin.)
 *
 *  A transaction carries a rate with six decimals, and the rule's rate is a
 *  division that seldom ends there (1.20 / 1.50 does, 1 / 3 does not). The two
 *  are the same when they are the same number written with six decimals. */
bool IsRuleRate(double proposed_rate, double rule_rate);

/** Currency Exchange Transaction Structure */
struct CurrencyExchange {
    uint256 exchange_id;
    CPubKey from_user;
    CPubKey to_user;
    std::string from_currency;        // Source currency (e.g., "OUSD")
    std::string to_currency;          // Target currency (e.g., "OEUR")
    CAmount from_amount;              // Amount in source currency
    CAmount to_amount;                // Amount in target currency
    double exchange_rate;             // Rate used for exchange
    int64_t timestamp;                // Unix timestamp
    int block_height;                 // Block height when created
    bool is_executed;                 // Whether exchange was executed
    bool is_validated;                // Whether exchange was validated
    std::string memo;                 // Optional memo
    uint256 tx_hash;                  // Transaction hash
    
    CurrencyExchange()
        : exchange_id(), from_user(), to_user(), from_currency(), to_currency(),
          from_amount(0), to_amount(0), exchange_rate(0.0), timestamp(0),
          block_height(0), is_executed(false), is_validated(false), tx_hash() {}
    
    SERIALIZE_METHODS(CurrencyExchange, obj) {
        READWRITE(obj.exchange_id, obj.from_user, obj.to_user, obj.from_currency, obj.to_currency,
                  obj.from_amount, obj.to_amount, obj.exchange_rate, obj.timestamp,
                  obj.block_height, obj.is_executed, obj.is_validated, obj.memo, obj.tx_hash);
    }
    
    uint256 GetHash() const;
    bool IsValid() const;
    std::string ToString() const;
};

/** Currency Exchange Manager */
class CurrencyExchangeManager {
public:
    CurrencyExchangeManager();
    ~CurrencyExchangeManager();
    
    // ===== Exchange Creation =====
    
    /** Create a new currency exchange */
    std::optional<CurrencyExchange> CreateExchange(
        const CPubKey& from_user,
        const CPubKey& to_user,
        const std::string& from_currency,
        const std::string& to_currency,
        CAmount from_amount,
        const std::string& memo = "");
    
    /** Validate exchange rate against measured rates */
    bool ValidateExchangeRate(
        const std::string& from_currency,
        const std::string& to_currency,
        double proposed_rate) const;
    
    /** Get current exchange rate between currencies */
    std::optional<double> GetCurrentExchangeRate(
        const std::string& from_currency,
        const std::string& to_currency) const;
    
    // ===== Exchange Execution =====
    
    /** Execute a currency exchange */
    bool ExecuteExchange(const uint256& exchange_id, const CTransaction& tx);
    
    /** Validate exchange transaction */
    bool ValidateExchangeTransaction(const CTransaction& tx) const;
    
    /** Get exchange by ID */
    std::optional<CurrencyExchange> GetExchange(const uint256& exchange_id) const;
    
    /** Get all exchanges for a user */
    std::vector<CurrencyExchange> GetUserExchanges(const CPubKey& user) const;
    
    /** Get exchanges in time range */
    std::vector<CurrencyExchange> GetExchangesInRange(
        int64_t start_time, int64_t end_time) const;
    
    // ===== Rate Management =====
    
    /** Update exchange rate from measurement system */
    void UpdateExchangeRate(
        const std::string& from_currency,
        const std::string& to_currency,
        double rate,
        int64_t timestamp);
    
    /** Check if exchange rate is valid */
    bool IsExchangeRateValid(
        const std::string& from_currency,
        const std::string& to_currency) const;
    
    /** Get rate deviation from measured rate */
    double GetRateDeviation(
        const std::string& from_currency,
        const std::string& to_currency,
        double proposed_rate) const;
    
    // ===== Statistics =====
    
    /** Get exchange statistics */
    std::map<std::string, int64_t> GetExchangeStatistics() const;
    
    /** Get volume by currency pair */
    std::map<std::string, CAmount> GetExchangeVolumeByPair() const;
    
    /** Get daily exchange volume */
    CAmount GetDailyExchangeVolume(const std::string& date) const;
    
    // ===== Utility Functions =====
    
    /** Calculate exchange amount */
    CAmount CalculateExchangeAmount(
        CAmount from_amount,
        double exchange_rate) const;
    
    /** Format exchange rate */
    std::string FormatExchangeRate(double rate) const;
    
    /** Check if currencies are supported */
    bool IsCurrencySupported(const std::string& currency) const;
    
    /** Get supported currency pairs */
    std::vector<std::pair<std::string, std::string>> GetSupportedPairs() const;
    
    // ===== Cross-O Currency Exchange Rate Calculation =====
    
    /** Rate between two O currencies: the ratio of their measured water prices
     *  (WaterPriceParityRate). No value when either water price is not known.
     *  A currency whose fiat currency has disappeared exchanges 1:1 with every
     *  other O currency (decided 12 December 2026). */
    std::optional<double> CalculateOCurrencyExchangeRate(
        const std::string& from_o_currency,
        const std::string& to_o_currency) const;
    
    /** The measured water price of a fiat currency used for that rate: the
     *  average of the last REFERENCE_WATER_PRICE_DAYS days, when there are
     *  enough measurements for it to be significant. */
    std::optional<double> ReferenceWaterPrice(const std::string& fiat_currency) const;
    
    /** Check if currency is an O currency */
    bool IsOCurrency(const std::string& currency) const;
    
    /** Get corresponding fiat currency for O currency */
    std::string GetCorrespondingFiatCurrency(const std::string& o_currency) const;
    
    // ===== Data Management =====
    
    /** Prune old exchange data */
    void PruneOldData(int64_t cutoff_time);
    
    /** Clear all data (for testing) */
    void ClearAllData();
    
    /** Get all supported O currencies */
    std::vector<std::string> GetSupportedCurrencies() const;

private:
    // Storage
    std::map<uint256, CurrencyExchange> m_exchanges;
    std::map<std::string, double> m_exchange_rates;  // Key: "from_to" (e.g., "OUSD_OEUR")
    std::map<std::string, int64_t> m_rate_timestamps; // When rate was last updated
    
    // Statistics
    struct ExchangeStats {
        int64_t total_exchanges;
        int64_t total_volume;
        std::map<std::string, int64_t> exchanges_by_pair;
        std::map<std::string, CAmount> volume_by_pair;
    } m_stats;
    
    // Helper functions
    std::string MakeRateKey(const std::string& from, const std::string& to) const;
    bool IsRateExpired(const std::string& rate_key) const;
    void UpdateStatistics(const CurrencyExchange& exchange);
};

/** Global currency exchange manager instance */
extern CurrencyExchangeManager g_currency_exchange_manager;

#endif // BITCOIN_CONSENSUS_CURRENCY_EXCHANGE_H
