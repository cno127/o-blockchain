// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_MEASUREMENT_MEASUREMENT_SYSTEM_H
#define BITCOIN_MEASUREMENT_MEASUREMENT_SYSTEM_H

#include <primitives/transaction.h>
#include <pubkey.h>
#include <uint256.h>
#include <consensus/amount.h>
#include <serialize.h>

#include <cmath>
#include <map>
#include <vector>
#include <optional>
#include <string>
#include <set>

namespace OMeasurement {

/** The one scale of a water price.
 *
 *  A stored water price is in millionths of the fiat unit: 1.50 dollars is
 *  1,500,000. It is the scale a water price transaction carries, so a price
 *  goes from a transaction to the record unchanged.
 *
 *  Every average of water prices is in fiat units (1.50), which is also the
 *  scale of an exchange rate. A water price and an exchange rate can be
 *  compared only in that form: use WaterPriceToFiat on a stored price. */
inline constexpr int64_t WATER_PRICE_UNITS{1'000'000};
inline double WaterPriceToFiat(int64_t stored_price) { return static_cast<double>(stored_price) / WATER_PRICE_UNITS; }
inline int64_t WaterPriceFromFiat(double fiat_price) { return std::llround(fiat_price * WATER_PRICE_UNITS); }

/** The time an invited user has to answer, counted from the time of the block
 *  that carries the invitation (decided 13 December 2026, "I think 24 hours
 *  for online measurement and 72 for offline"). The last second counts.
 *  Online: the proof is a link. Offline: a picture and a place. */
inline constexpr int64_t INVITE_ANSWER_SECONDS_ONLINE{24 * 60 * 60};
inline constexpr int64_t INVITE_ANSWER_SECONDS_OFFLINE{72 * 60 * 60};

/** Measurement Type Enumeration */
enum class MeasurementType : uint8_t {
    WATER_PRICE = 0,
    EXCHANGE_RATE = 1,
    WATER_PRICE_OFFLINE_VALIDATION = 2,
    EXCHANGE_RATE_OFFLINE_VALIDATION = 3,
    URL_SUBMISSION = 4,
    ONLINE_WATER_PRICE_VALIDATION = 5,
    ONLINE_EXCHANGE_VALIDATION = 6,
    // New automated validation types
    ONLINE_WATER_PRICE_MEASUREMENT = 7,    // User provides URL + value
    OFFLINE_WATER_PRICE_MEASUREMENT = 8,   // User provides image + value + location
    ONLINE_EXCHANGE_RATE_MEASUREMENT = 9,  // User provides URL + value
    OFFLINE_EXCHANGE_RATE_MEASUREMENT = 10 // User provides image + value + location
};

/** Measurement Source Types */
enum class MeasurementSource : uint8_t {
    USER_ONLINE = 0,      // User provides online data
    USER_OFFLINE = 1,     // User provides offline data
    BOT_ONLINE = 2,       // Bot scrapes online data
    BOT_OFFLINE = 3       // Bot processes offline data
};

/** Automated Validation Result */
enum class AutomatedValidationResult : uint8_t {
    PASSED = 0,           // Passed all automated checks
    FAILED_GAUSSIAN = 1,  // Failed Gaussian range validation
    FAILED_TIMESTAMP = 2, // Failed timestamp validation (offline)
    FAILED_URL = 3,       // Failed URL validation (online)
    FAILED_LOCATION = 4,  // Failed location validation (offline)
    FAILED_FORMAT = 5     // Failed format validation
};

/** Automated Validation Information */
struct AutomatedValidationInfo {
    AutomatedValidationResult result;
    std::string failure_reason;
    double gaussian_deviation;       // How many standard deviations from mean
    bool timestamp_valid;            // For offline measurements
    bool url_accessible;             // For online measurements
    bool location_valid;             // For offline measurements
    int64_t validation_timestamp;    // When automated validation was performed
    
    AutomatedValidationInfo() 
        : result(AutomatedValidationResult::PASSED), failure_reason(), 
          gaussian_deviation(0.0), timestamp_valid(true), url_accessible(true),
          location_valid(true), validation_timestamp(0) {}
    
    SERIALIZE_METHODS(AutomatedValidationInfo, obj) {
        // Convert double to int64_t for serialization (6 decimal precision)
        int64_t gaussian_deviation_int = static_cast<int64_t>(obj.gaussian_deviation * 1000000);
        uint8_t result_val = static_cast<uint8_t>(obj.result);
        
        READWRITE(result_val, obj.failure_reason, gaussian_deviation_int,
                  obj.timestamp_valid, obj.url_accessible, obj.location_valid,
                  obj.validation_timestamp);
        
        // On read, convert back from int64_t to double
        SER_READ(obj, obj.result = static_cast<AutomatedValidationResult>(result_val));
        SER_READ(obj, obj.gaussian_deviation = static_cast<double>(gaussian_deviation_int) / 1000000.0);
    }
};

/** Water Price Measurement Structure */
struct WaterPriceMeasurement {
    uint256 measurement_id;
    CPubKey submitter;
    std::string currency_code;       // USD, EUR, JPY, etc.
    int64_t price;                   // Price FOR THE CONTAINER, in millionths of the fiat unit (WATER_PRICE_UNITS)
    double volume;                   // Volume of container (e.g., 1.0, 0.95, 33.8): for display, no rule reads it
    std::string volume_unit;         // Its unit, as primitives/o_container.h names it ("L", "mL", "US fl oz", ...)
    int64_t price_per_liter;         // Price of ONE LITER, same scale as `price`: WHAT EVERY AVERAGE READS
    int64_t volume_microliters;      // The container in millionths of a liter, rounded down (33.8 US fl oz = 999,585)
    std::string location;            // Geographic location (for offline measurements)
    std::string source_url;          // Source URL (for online measurements)
    std::string proof_image_hash;    // IPFS or SHA256 hash of proof image
    int64_t timestamp;               // Unix timestamp
    int block_height;                // Block height when submitted
    bool is_validated;               // Whether validated by other users
    std::vector<CPubKey> validators; // The invited validators who said yes
    std::vector<CPubKey> validators_against; // The invited validators who said no
    double confidence_score;         // Confidence score (0.0 to 1.0)
    uint256 invite_id;               // Invitation that prompted this measurement
    MeasurementSource source;        // Source type (user/bot, online/offline)
    AutomatedValidationInfo auto_validation; // Automated validation results
    
    WaterPriceMeasurement() 
        : measurement_id(), submitter(), currency_code(), price(0), volume(1.0), 
          volume_unit("L"), price_per_liter(0), volume_microliters(1'000'000), location(),
          source_url(), proof_image_hash(), timestamp(0), block_height(0), is_validated(false),
          confidence_score(0.0), invite_id(), source(MeasurementSource::USER_ONLINE) {}
    
    SERIALIZE_METHODS(WaterPriceMeasurement, obj) {
        // Convert doubles to int64_t for serialization (6 decimal precision)
        // Rounded, not cut: a value made from a whole number of millionths is
        // written as that number, and read back as it was.
        int64_t volume_int = static_cast<int64_t>(std::llround(obj.volume * 1000000));
        int64_t confidence_int = static_cast<int64_t>(std::llround(obj.confidence_score * 1000000));
        uint8_t source_val = static_cast<uint8_t>(obj.source);
        
        READWRITE(obj.measurement_id, obj.submitter, obj.currency_code, obj.price,
                  volume_int, obj.volume_unit, obj.price_per_liter, obj.volume_microliters,
                  obj.location, obj.source_url, obj.proof_image_hash, obj.timestamp, obj.block_height,
                  obj.is_validated, obj.validators, confidence_int, obj.invite_id,
                  source_val, obj.auto_validation, obj.validators_against);
        
        // On read, convert back from int64_t to double
        SER_READ(obj, obj.volume = static_cast<double>(volume_int) / 1000000.0);
        SER_READ(obj, obj.confidence_score = static_cast<double>(confidence_int) / 1000000.0);
        SER_READ(obj, obj.source = static_cast<MeasurementSource>(source_val));
    }
    
    uint256 GetHash() const;
};

/** Exchange Rate Measurement Structure */
struct ExchangeRateMeasurement {
    uint256 measurement_id;
    CPubKey submitter;
    std::string from_currency;       // Source currency (e.g., USD)
    std::string to_currency;         // Target currency (e.g., EUR)
    double exchange_rate;            // Exchange rate value
    std::string location;            // Geographic location (for offline measurements)
    std::string source_url;          // Source URL (for online measurements)
    std::string proof_image_hash;    // IPFS or SHA256 hash of proof
    int64_t timestamp;               // Unix timestamp
    int block_height;                // Block height when submitted
    bool is_validated;               // Whether validated
    std::vector<CPubKey> validators; // The invited validators who said yes
    std::vector<CPubKey> validators_against; // The invited validators who said no
    uint256 invite_id;               // Invitation ID
    MeasurementSource source;        // Source type (user/bot, online/offline)
    AutomatedValidationInfo auto_validation; // Automated validation results
    
    ExchangeRateMeasurement()
        : measurement_id(), submitter(), from_currency(), to_currency(),
          exchange_rate(0.0), location(), source_url(), proof_image_hash(), timestamp(0),
          block_height(0), is_validated(false), invite_id(), source(MeasurementSource::USER_ONLINE) {}
    
    SERIALIZE_METHODS(ExchangeRateMeasurement, obj) {
        // Convert double to int64_t for serialization (6 decimal precision)
        // Rounded, not cut: a rate made from a whole number of millionths (at
        // most MAX_RATE) is written as that number, and read back as it was.
        int64_t exchange_rate_int = static_cast<int64_t>(std::llround(obj.exchange_rate * 1000000));
        uint8_t source_val = static_cast<uint8_t>(obj.source);
        
        READWRITE(obj.measurement_id, obj.submitter, obj.from_currency, obj.to_currency,
                  exchange_rate_int, obj.location, obj.source_url, obj.proof_image_hash, obj.timestamp,
                  obj.block_height, obj.is_validated, obj.validators, obj.invite_id,
                  source_val, obj.auto_validation, obj.validators_against);
        
        // On read, convert back from int64_t to double
        SER_READ(obj, obj.source = static_cast<MeasurementSource>(source_val));
        SER_READ(obj, obj.exchange_rate = static_cast<double>(exchange_rate_int) / 1000000.0);
    }
    
    uint256 GetHash() const;
};

/** The validations a measurement needs before it counts (issue #19, decided
 *  15 December 2026: two, a third when the two disagree). As many validators
 *  are drawn and invited by the block for each measurement that waits. */
inline constexpr int VALIDATORS_PER_MEASUREMENT{2};

/** The most validators one measurement is given: the two, and a third when
 *  they disagree. */
inline constexpr int VALIDATORS_MAX_PER_MEASUREMENT{3};

/** A measurement counts once as many validators said yes as
 *  VALIDATORS_PER_MEASUREMENT: both of the two, or two of the three. */
constexpr bool ValidationAccepts(size_t yes, size_t /*no*/)
{
    return yes >= static_cast<size_t>(VALIDATORS_PER_MEASUREMENT);
}

/** It is refused, for good, once as many said no. */
constexpr bool ValidationRefuses(size_t /*yes*/, size_t no)
{
    return no >= static_cast<size_t>(VALIDATORS_PER_MEASUREMENT);
}

/** How many invitations to validate a measurement calls for, from the answers
 *  it has: two; a third when one said yes and one said no; none once it is
 *  decided. A validator who has not answered holds their seat: silence is not
 *  a disagreement. */
constexpr int ValidationSeatsNeeded(size_t yes, size_t no)
{
    if (ValidationAccepts(yes, no) || ValidationRefuses(yes, no)) return 0;
    return (yes > 0 && no > 0) ? VALIDATORS_MAX_PER_MEASUREMENT : VALIDATORS_PER_MEASUREMENT;
}

/** How many invitations to validate one measurement may receive in all, the
 *  first two included: once it has had that many and is still not decided, no
 *  one else is asked and it never counts. Without a limit a measurement nobody
 *  answers for would be offered again for ever. */
inline constexpr int VALIDATION_INVITATIONS_MAX_PER_MEASUREMENT{8};

/** The kinds of invitation that ask to validate a measurement. */
constexpr bool IsValidationInviteType(MeasurementType type)
{
    return type == MeasurementType::WATER_PRICE_OFFLINE_VALIDATION || type == MeasurementType::ONLINE_WATER_PRICE_VALIDATION ||
           type == MeasurementType::ONLINE_EXCHANGE_VALIDATION;
}

/** Measurement Invitation Structure */
struct MeasurementInvite {
    uint256 invite_id;
    CPubKey invited_user;
    MeasurementType type;
    std::string currency_code;       // Optional: specific currency for measurement
    int64_t created_at;              // Unix timestamp when created
    int64_t expires_at;              // Unix timestamp when expires
    bool is_used;                    // Whether invite has been used
    bool is_expired;                 // Whether invite has expired
    int block_height;                // Block height when created
    
    uint256 measurement_id;          // The measurement to validate (an invitation to validate only; written for those kinds only)

    /** An invitation to validate holds a seat of its measurement until it is
     *  given up: not answered, and its time over at a block (is_expired is
     *  written by that block, never by the clock). An answered one holds it for good. */
    bool HoldsSeat() const { return is_used || !is_expired; }

    MeasurementInvite()
        : invite_id(), invited_user(), type(MeasurementType::WATER_PRICE),
          currency_code(), created_at(0), expires_at(0), is_used(false),
          is_expired(false), block_height(0) {}
    
    SERIALIZE_METHODS(MeasurementInvite, obj) {
        uint8_t type_val = static_cast<uint8_t>(obj.type);
        READWRITE(obj.invite_id, obj.invited_user, type_val,
                  obj.currency_code, obj.created_at, obj.expires_at, obj.is_used,
                  obj.is_expired, obj.block_height);
        SER_READ(obj, obj.type = static_cast<MeasurementType>(type_val));
        if (IsValidationInviteType(static_cast<MeasurementType>(type_val))) {
            READWRITE(obj.measurement_id);
        } else {
            SER_READ(obj, obj.measurement_id.SetNull());
        }
    }
    
    bool IsValid(int64_t current_time) const;
    uint256 GetHash() const;
};

/** Validated URL for Bot Crawling */
struct ValidatedURL {
    uint256 url_id;
    std::string url;
    MeasurementType type;            // WATER_PRICE or EXCHANGE_RATE
    std::string currency_code;       // Currency this URL provides data for
    CPubKey submitter;
    std::vector<CPubKey> validators; // Users who validated this URL
    int64_t last_checked;            // Last time bot checked this URL
    bool is_active;                  // Whether URL is still valid
    double reliability_score;        // Reliability score (0.0 to 1.0)
    int validation_count;            // Number of validations
    int block_height;                // Block height when submitted
    
    ValidatedURL()
        : url_id(), url(), type(MeasurementType::WATER_PRICE), currency_code(),
          submitter(), last_checked(0), is_active(true), reliability_score(1.0),
          validation_count(0), block_height(0) {}
    
    SERIALIZE_METHODS(ValidatedURL, obj) {
        // Convert double to int64_t for serialization (6 decimal precision)
        int64_t reliability_int = static_cast<int64_t>(obj.reliability_score * 1000000);
        uint8_t type_val = static_cast<uint8_t>(obj.type);
        
        READWRITE(obj.url_id, obj.url, type_val, obj.currency_code,
                  obj.submitter, obj.validators, obj.last_checked, obj.is_active,
                  reliability_int, obj.validation_count, obj.block_height);
        
        // On read, convert back from int64_t to double
        SER_READ(obj, obj.type = static_cast<MeasurementType>(type_val));
        SER_READ(obj, obj.reliability_score = static_cast<double>(reliability_int) / 1000000.0);
    }
    
    uint256 GetHash() const;
};

/** Statistical Confidence Levels */
enum class ConfidenceLevel {
    INSUFFICIENT_DATA = 0,    // Less than MIN_MEASUREMENTS_FOR_SIGNIFICANT_AVERAGE
    LOW_CONFIDENCE = 1,       // MIN_MEASUREMENTS_FOR_SIGNIFICANT_AVERAGE to MIN_MEASUREMENTS_FOR_HIGH_CONFIDENCE-1
    HIGH_CONFIDENCE = 2,      // MIN_MEASUREMENTS_FOR_HIGH_CONFIDENCE or more
    VERY_HIGH_CONFIDENCE = 3  // 20+ measurements
};

/** Average with Confidence Information */
struct AverageWithConfidence {
    double value;
    int measurement_count;
    double std_deviation;
    ConfidenceLevel confidence_level;
    bool is_statistically_significant;
    
    AverageWithConfidence() 
        : value(0.0), measurement_count(0), std_deviation(0.0), 
          confidence_level(ConfidenceLevel::INSUFFICIENT_DATA), is_statistically_significant(false) {}
    
    AverageWithConfidence(double val, int count, double std_dev)
        : value(val), measurement_count(count), std_deviation(std_dev) {
        UpdateConfidenceLevel();
    }
    
    void UpdateConfidenceLevel() {
        if (measurement_count < 5) { // MIN_MEASUREMENTS_FOR_SIGNIFICANT_AVERAGE
            confidence_level = ConfidenceLevel::INSUFFICIENT_DATA;
            is_statistically_significant = false;
        } else if (measurement_count < 10) { // MIN_MEASUREMENTS_FOR_HIGH_CONFIDENCE
            confidence_level = ConfidenceLevel::LOW_CONFIDENCE;
            is_statistically_significant = true;
        } else if (measurement_count < 20) {
            confidence_level = ConfidenceLevel::HIGH_CONFIDENCE;
            is_statistically_significant = true;
        } else {
            confidence_level = ConfidenceLevel::VERY_HIGH_CONFIDENCE;
            is_statistically_significant = true;
        }
    }
    
    std::string GetConfidenceString() const {
        switch (confidence_level) {
            case ConfidenceLevel::INSUFFICIENT_DATA: return "insufficient_data";
            case ConfidenceLevel::LOW_CONFIDENCE: return "low_confidence";
            case ConfidenceLevel::HIGH_CONFIDENCE: return "high_confidence";
            case ConfidenceLevel::VERY_HIGH_CONFIDENCE: return "very_high_confidence";
            default: return "unknown";
        }
    }
    
    SERIALIZE_METHODS(AverageWithConfidence, obj) {
        // Convert doubles to int64_t for serialization (6 decimal precision)
        int64_t value_int = static_cast<int64_t>(obj.value * 1000000);
        int64_t std_deviation_int = static_cast<int64_t>(obj.std_deviation * 1000000);
        uint8_t confidence_val = static_cast<uint8_t>(obj.confidence_level);
        
        READWRITE(value_int, obj.measurement_count, std_deviation_int, 
                  confidence_val, obj.is_statistically_significant);
        
        // On read, convert back from int64_t to double
        SER_READ(obj, obj.value = static_cast<double>(value_int) / 1000000.0);
        SER_READ(obj, obj.std_deviation = static_cast<double>(std_deviation_int) / 1000000.0);
        SER_READ(obj, obj.confidence_level = static_cast<ConfidenceLevel>(confidence_val));
    }
};

/** Daily Average Statistics */
struct DailyAverage {
    std::string currency_code;
    std::string date;                // YYYY-MM-DD format
    double avg_water_price;          // Average water price
    double avg_exchange_rate;        // Average exchange rate (if applicable)
    int measurement_count;           // Number of measurements used
    double std_deviation;            // Standard deviation
    bool is_stable;                  // Currency stability status
    int block_height;                // Block height when calculated
    ConfidenceLevel confidence_level; // Statistical confidence level
    bool is_statistically_significant; // Whether the average is statistically significant
    
    DailyAverage()
        : currency_code(), date(), avg_water_price(0.0), avg_exchange_rate(0.0),
          measurement_count(0), std_deviation(0.0), is_stable(true), block_height(0),
          confidence_level(ConfidenceLevel::INSUFFICIENT_DATA), is_statistically_significant(false) {}
    
    SERIALIZE_METHODS(DailyAverage, obj) {
        // Convert doubles to int64_t for serialization (6 decimal precision)
        int64_t avg_water_price_int = static_cast<int64_t>(obj.avg_water_price * 1000000);
        int64_t avg_exchange_rate_int = static_cast<int64_t>(obj.avg_exchange_rate * 1000000);
        int64_t std_deviation_int = static_cast<int64_t>(obj.std_deviation * 1000000);
        uint8_t confidence_val = static_cast<uint8_t>(obj.confidence_level);
        
        READWRITE(obj.currency_code, obj.date, avg_water_price_int, avg_exchange_rate_int,
                  obj.measurement_count, std_deviation_int, obj.is_stable, obj.block_height,
                  confidence_val, obj.is_statistically_significant);
        
        // On read, convert back from int64_t to double
        SER_READ(obj, obj.avg_water_price = static_cast<double>(avg_water_price_int) / 1000000.0);
        SER_READ(obj, obj.avg_exchange_rate = static_cast<double>(avg_exchange_rate_int) / 1000000.0);
        SER_READ(obj, obj.std_deviation = static_cast<double>(std_deviation_int) / 1000000.0);
        SER_READ(obj, obj.confidence_level = static_cast<ConfidenceLevel>(confidence_val));
    }
};

/** Reward amounts for different measurement types */
namespace Rewards {
    // O Blockchain uses 2 decimal places (100 cents per O)
    // This allows precision for water prices like $1.50, $2.25, etc.
    // Reward structure based on effort and value provided:
    // - Initial measurements: Base reward for data collection
    // - Online validation: Low effort, remote verification
    // - Offline validation: High effort, requires physical travel and verification
    
    static constexpr CAmount WATER_PRICE_MEASUREMENT = 5000;     // 50.00 O (~$50-100, initial measurement)
    static constexpr CAmount EXCHANGE_RATE_MEASUREMENT = 5000;   // 50.00 O (~$50-100, initial measurement)
    static constexpr CAmount URL_SUBMISSION = 2000;              // 20.00 O (~$20-40, valuable one-time contribution)
    
    // Validation rewards - significantly higher for offline due to travel requirements
    static constexpr CAmount ONLINE_VALIDATION = 1000;           // 10.00 O (~$10-20, remote verification)
    static constexpr CAmount WATER_PRICE_OFFLINE_VALIDATION = 8000;      // 80.00 O (~$80-160, requires travel + verification)
    static constexpr CAmount EXCHANGE_RATE_OFFLINE_VALIDATION = 8000;    // 80.00 O (~$80-160, requires travel + verification)
}

/** Configuration parameters */
namespace Config {
    static constexpr int WATER_AVERAGE_TIME_LAPSE = 30;              // Days for water price average
    static constexpr int EXCHANGE_AVERAGE_TIME_LAPSE = 7;            // Days for exchange rate average
    static constexpr int INVITE_EXPIRATION_DAYS = 3;                 // The hand command 'createinvites' only (nothing it makes reaches the chain); on the chain: INVITE_ANSWER_SECONDS_*
    static constexpr double GAUSSIAN_STD_THRESHOLD = 2.0;            // Standard deviations for outliers
    
    // Statistical significance requirements
    static constexpr int MIN_MEASUREMENTS_FOR_SIGNIFICANT_AVERAGE = 5;    // Minimum measurements for statistical significance
    static constexpr int MIN_MEASUREMENTS_FOR_HIGH_CONFIDENCE = 10;       // Minimum measurements for high confidence
    static constexpr int MIN_MEASUREMENTS_FOR_DAILY_AVERAGE = 3;          // Minimum measurements for daily average
    
    // Dynamic measurement targets
    static constexpr int MIN_DAILY_MEASUREMENTS = 50;                // Minimum daily measurements (floor)
    static constexpr int MAX_DAILY_MEASUREMENTS = 300;               // Maximum daily measurements (ceiling)
    static constexpr int EARLY_STAGE_TARGET = 200;                   // Target when data is scarce (first 30 days)
    static constexpr int STABLE_TARGET = 75;                         // Target when measurements are stable
    static constexpr int VOLATILE_TARGET = 150;                      // Target when measurements are volatile
    static constexpr int VOLATILITY_LOOKBACK_DAYS = 7;               // Days to look back for volatility calculation
    static constexpr double HIGH_VOLATILITY_THRESHOLD = 0.15;        // 15% coefficient of variation = high volatility
    static constexpr double LOW_VOLATILITY_THRESHOLD = 0.05;         // 5% coefficient of variation = low volatility
    static constexpr int EARLY_STAGE_DAYS = 30;                      // Days considered "early stage" with scarce data
    
    // Automated validation parameters
    static constexpr double GAUSSIAN_ACCEPTANCE_THRESHOLD = 3.0;     // Accept measurements within 3 standard deviations
    static constexpr int OFFLINE_TIMESTAMP_TOLERANCE = 3600;         // 60 minutes in seconds
    static constexpr int URL_VALIDATION_TIMEOUT = 10;                // 10 seconds timeout for URL validation
    static constexpr int MIN_LOCATION_LENGTH = 3;                    // Minimum location string length
    static constexpr int MAX_LOCATION_LENGTH = 200;                  // Maximum location string length
    
    // Automatic invitation triggers
    static constexpr int AUTO_INVITE_CHECK_INTERVAL = 1800;          // Check every 30 minutes (1800 seconds)
    static constexpr int AUTO_INVITE_BLOCK_INTERVAL = 10;            // Check every 10 blocks
    static constexpr double MEASUREMENT_GAP_THRESHOLD = 0.8;         // Create invites when gap > 80% of target
    static constexpr int MAX_AUTO_INVITES_PER_CURRENCY = 50;         // Maximum auto invites per currency per check
    static constexpr int AUTO_INVITE_COOLDOWN = 3600;                // 1 hour cooldown between auto invites for same currency
}

/** Measurement System Manager */
class MeasurementSystem {
public:
    MeasurementSystem();
    
    // ===== Water Price Measurements =====
    
    // NOTE: Measurement submission is now done via blockchain transactions.
    // Use RPC commands: submitwaterpricetx, submitexchangeratetx, submitvalidationtx
    // Data is automatically extracted from blockchain to CMeasurementDB
    
    /** Get a water price measurement from database */
    std::optional<WaterPriceMeasurement> GetWaterPriceMeasurement(const uint256& measurement_id) const;
    
    /** Get all water price measurements for a currency in a time range from database */
    std::vector<WaterPriceMeasurement> GetWaterPricesInRange(
        const std::string& currency, int64_t start_time, int64_t end_time) const;
    
    // ===== Exchange Rate Measurements =====
    
    /** Get an exchange rate measurement from database */
    std::optional<ExchangeRateMeasurement> GetExchangeRateMeasurement(const uint256& measurement_id) const;
    
    /** Get all exchange rate measurements in a time range from database */
    std::vector<ExchangeRateMeasurement> GetExchangeRatesInRange(
        const std::string& from_currency, const std::string& to_currency,
        int64_t start_time, int64_t end_time) const;
    
    // ===== Invitations =====
    
    // NOTE: Invitations should now be created as blockchain transactions (MEASUREMENT_INVITE)
    // These legacy functions create invites in RAM only - they should be updated to create
    // blockchain transactions or removed entirely.
    // TODO: Update these to create MEASUREMENT_INVITE blockchain transactions
    
    /** Create measurement invites for users (height parameter for bootstrap mode threshold) */
    std::vector<MeasurementInvite> CreateInvites(
        int count, MeasurementType type, const std::string& currency_code = "", int height = 0);
    
    /** Create invitations to achieve target measurement count (DEPRECATED - creates RAM-only invites) */
    std::vector<MeasurementInvite> CreateInvitesForTargetMeasurements(
        int target_measurements, MeasurementType type, const std::string& currency_code = "");
    
    /** Broadcast invitations to P2P network */
    void BroadcastInvites(const std::vector<MeasurementInvite>& invites);
    
    /** Check if measurement type is ready for invitations */
    bool CheckMeasurementReadiness(MeasurementType type, const std::string& currency_code, int height = 0) const;
    
    /** Get O currency code from fiat currency code */
    std::string GetOCurrencyFromFiat(const std::string& fiat_currency) const;
    
    /** Get string representation of measurement type */
    std::string GetMeasurementTypeString(MeasurementType type) const;
    
    // ===== Dynamic Measurement Targets =====
    
    /** Calculate dynamic measurement target based on volatility and data availability */
    int CalculateDynamicMeasurementTarget(MeasurementType type, const std::string& currency) const;
    
    /** Calculate volatility (coefficient of variation) for measurements */
    double CalculateVolatility(MeasurementType type, const std::string& currency, int days) const;
    
    /** Check if currency is in early stage (scarce data) */
    bool IsEarlyStage(MeasurementType type, const std::string& currency) const;
    
    /** Get current measurement target for a currency */
    int GetCurrentMeasurementTarget(MeasurementType type, const std::string& currency) const;
    
    /** Get measurement target statistics */
    std::map<std::string, int> GetMeasurementTargetStatistics() const;
    
    /** Get supported O currencies (e.g., OUSD, OEUR) */
    std::vector<std::string> GetSupportedOCurrencies() const;
    
    /** Get supported fiat currencies corresponding to O currencies (e.g., USD, EUR) */
    std::vector<std::string> GetSupportedFiatCurrencies() const;
    
    // ===== Automated Validation System =====
    
    /** Perform automated validation on a measurement */
    AutomatedValidationInfo PerformAutomatedValidation(const WaterPriceMeasurement& measurement) const;
    AutomatedValidationInfo PerformAutomatedValidation(const ExchangeRateMeasurement& measurement) const;
    
    /** Validate measurement value against Gaussian range */
    bool ValidateGaussianRange(MeasurementType type, const std::string& currency, double value, double& deviation) const;
    
    /** Validate timestamp for offline measurements (within 60 minutes) */
    bool ValidateTimestamp(int64_t measurement_timestamp, int64_t current_timestamp) const;
    
    /** Validate URL accessibility for online measurements */
    bool ValidateURL(const std::string& url) const;
    
    /** Validate location format for offline measurements */
    bool ValidateLocation(const std::string& location) const;
    
    /** Get Gaussian range for a currency */
    std::pair<double, double> GetGaussianRange(MeasurementType type, const std::string& currency) const;
    
    /** Submit measurement with automated validation */
    uint256 SubmitMeasurementWithValidation(const WaterPriceMeasurement& measurement);
    uint256 SubmitMeasurementWithValidation(const ExchangeRateMeasurement& measurement);
    
    // ===== Automatic Invitation Triggers =====
    
    /** Check and create invitations automatically based on targets */
    void CheckAndCreateInvitations();
    
    /** Monitor measurement targets for all currencies */
    void MonitorMeasurementTargets();
    
    /** Check if a currency needs more measurements */
    bool NeedsMoreMeasurements(MeasurementType type, const std::string& currency) const;
    
    /** Get measurement gap for a currency (target - current) */
    int GetMeasurementGap(MeasurementType type, const std::string& currency) const;
    
    /** Create automatic invitations for a currency if needed */
    void CreateAutomaticInvitations(MeasurementType type, const std::string& currency);
    
    /** Check if invite is valid */
    bool IsInviteValid(const uint256& invite_id, int64_t current_time) const;
    
    /** Check if invite is valid for specific user (SECURITY CHECK) */
    bool IsInviteValidForUser(const uint256& invite_id, const CPubKey& submitter, int64_t current_time) const;
    
    /** Mark invite as used */
    bool MarkInviteUsed(const uint256& invite_id);
    
    /** Get invite by ID */
    std::optional<MeasurementInvite> GetInvite(const uint256& invite_id) const;
    
    /** Get invite details for security auditing */
    std::optional<std::string> GetInviteDetails(const uint256& invite_id) const;
    
    /** Expire old invites */
    void ExpireOldInvites(int64_t current_time);
    
    // ===== Validated URLs =====
    
    /** Submit a URL for validation */
    uint256 SubmitURL(const ValidatedURL& url);
    
    /** Validate a URL */
    bool ValidateURL(const uint256& url_id, const CPubKey& validator);
    
    /** Get all active URLs for a type and currency */
    std::vector<ValidatedURL> GetActiveURLs(MeasurementType type, const std::string& currency) const;
    
    /** Update URL reliability score */
    void UpdateURLReliability(const uint256& url_id, bool successful);
    
    // ===== Statistics & Averages =====
    
    /** Calculate average water price for a currency with confidence information */
    std::optional<AverageWithConfidence> GetAverageWaterPriceWithConfidence(const std::string& currency, int days) const;
    
    /** Calculate average exchange rate with confidence information */
    std::optional<AverageWithConfidence> GetAverageExchangeRateWithConfidence(
        const std::string& from_currency, const std::string& to_currency, int days) const;

    /** The same two averages over the days that end at the given time instead of the node's clock (issue #5) */
    std::optional<AverageWithConfidence> GetAverageWaterPriceWithConfidenceAt(const std::string& currency, int days, int64_t end_time) const;
    std::optional<AverageWithConfidence> GetAverageExchangeRateWithConfidenceAt(
        const std::string& from_currency, const std::string& to_currency, int days, int64_t end_time) const;
    
    /** Calculate average water price for a currency (legacy - returns nullopt if not statistically significant) */
    std::optional<double> GetAverageWaterPrice(const std::string& currency, int days) const;
    
    /** Calculate average exchange rate (legacy - returns nullopt if not statistically significant) */
    std::optional<double> GetAverageExchangeRate(
        const std::string& from_currency, const std::string& to_currency, int days) const;
    
    /** Process O_ONLY currency measurement (water price in O coin) */
    void ProcessOOnlyCurrencyMeasurement(const std::string& currency,
                                       double water_price_in_o_coin,
                                       int height);
    
    // ===== O Currency ↔ Fiat Currency Validation =====
    
    /** Validate if currency pair is correct (O currency to its corresponding fiat) */
    bool IsValidOCurrencyToFiatPair(const std::string& o_currency, const std::string& fiat_currency) const;
    
    /** Get corresponding fiat currency for an O currency */
    std::string GetCorrespondingFiatCurrency(const std::string& o_currency) const;
    
    /** Get corresponding O currency for a fiat currency */
    std::string GetCorrespondingOCurrency(const std::string& fiat_currency) const;
    
    /** Check if currency is an O currency (prefixed with 'O') */
    bool IsOCurrency(const std::string& currency) const;
    
    /** Remove 'O' prefix from O currency to get fiat currency */
    std::string RemoveOPrefix(const std::string& o_currency) const;
    
    /** Add 'O' prefix to fiat currency to get O currency */
    std::string AddOPrefix(const std::string& fiat_currency) const;
    
    // ===== Water Price Stability Validation =====
    
    /** Check if O currency is stable based on water price comparison */
    bool IsOCurrencyStable(const std::string& o_currency, double measured_exchange_rate) const;
    
    /** Get theoretical exchange rate based on water price (should be 1:1) */
    double GetTheoreticalExchangeRate(const std::string& o_currency) const;
    
    /** Calculate stability deviation percentage */
    double CalculateStabilityDeviation(const std::string& o_currency, double measured_rate) const;
    
    /** Calculate Gaussian average (excludes outliers) */
    double CalculateGaussianAverage(const std::vector<double>& values) const;
    
    /** Calculate standard deviation */
    double CalculateStandardDeviation(const std::vector<double>& values) const;
    
    /** Get conversion rate (successful measurements / invites sent) */
    double GetConversionRate(MeasurementType type) const;
    
    /** Get daily average statistics */
    std::optional<DailyAverage> GetDailyAverage(const std::string& currency, const std::string& date) const;
    
    /** Store daily average */
    void StoreDailyAverage(const DailyAverage& avg);
    
    /** Calculate and store daily averages for all currencies */
    void CalculateDailyAverages(int height);
    
    /** Recalculate the stability status of every currency from the measurements
     *  of the 7 days that end at block_time. Called when a block joins the
     *  chain (OConsensus::ApplyOBlockState) and from nowhere else (issue #5). */
    void RecalculateCurrencyStabilityAt(int height, int64_t block_time);
    
    /** Get daily average water price for a specific date */
    std::optional<double> GetDailyAverageWaterPrice(const std::string& currency, const std::string& date) const;
    
    /** Get daily average exchange rate for O currency to fiat for a specific date */
    std::optional<double> GetDailyAverageExchangeRate(const std::string& o_currency, const std::string& date) const;
    
    /** Get all daily averages for a currency in date range */
    std::vector<DailyAverage> GetDailyAveragesInRange(const std::string& currency, 
                                                     const std::string& start_date, 
                                                     const std::string& end_date) const;

private:
    // Helper functions for daily average calculations
    void CalculateDailyAverageForCurrency(const std::string& currency, const std::string& date, int height);
    std::optional<double> GetDailyAverageWaterPriceInternal(const std::string& currency, const std::string& date) const;
    std::optional<double> GetDailyAverageExchangeRateInternal(const std::string& from_currency, const std::string& to_currency, const std::string& date) const;
    int GetDailyMeasurementCount(const std::string& currency, const std::string& date) const;
    double CalculateDailyStandardDeviation(const std::string& currency, const std::string& date) const;
    int64_t ParseDateToTimestamp(const std::string& date) const;
    
public:
    /** Format timestamp to YYYY-MM-DD string */
    std::string FormatDate(int64_t timestamp) const;
    // ===== Rewards =====
    
    /** Calculate reward for a measurement type */
    CAmount CalculateReward(MeasurementType type, double user_reputation = 1.0) const;
    
    // ===== Utility Functions =====
    
    /** Get total measurements count */
    size_t GetTotalMeasurementCount() const;
    
    /** Get measurement statistics */
    std::map<std::string, int> GetMeasurementStatistics() const;
    
    /** Clear old data (for maintenance) */
    void PruneOldData(int64_t cutoff_time);

private:
    // NOTE: Measurement data (water prices, exchange rates, invites) is now stored in blockchain
    // and extracted to CMeasurementDB. See src/measurement/o_measurement_db.h
    
    // Cache for daily averages (calculated from blockchain data)
    std::map<std::string, DailyAverage> m_daily_averages;  // Key: currency_date
    
    // URLs for bot crawling (still RAM-only for now - TODO: migrate to database)
    std::map<uint256, ValidatedURL> m_validated_urls;
    
    // Statistics
    struct Statistics {
        int64_t total_invites_sent;
        int64_t total_measurements_received;
        int64_t total_validations;
        std::map<MeasurementType, int64_t> measurements_by_type;
    } m_stats;
    
    // Conversion rate tracking per currency and measurement type
    struct ConversionRate {
        int64_t invites_sent;
        int64_t measurements_completed;
        double rate;  // measurements_completed / invites_sent
        int64_t last_updated;
        
        ConversionRate() : invites_sent(0), measurements_completed(0), rate(0.5), last_updated(0) {}
    };
    
    // Key format: "currency_code:measurement_type" (e.g., "OUSD:0", "OEUR:1")
    std::map<std::string, ConversionRate> m_conversion_rates;
    
    // Automatic invitation cooldown tracking
    struct AutoInviteCooldown {
        int64_t last_invite_time;
        int invites_sent;
        
        AutoInviteCooldown() : last_invite_time(0), invites_sent(0) {}
    };
    
    // Key format: "currency_code:measurement_type" (e.g., "USD:0", "OUSD:1")
    std::map<std::string, AutoInviteCooldown> m_auto_invite_cooldowns;
    
    // Helper functions
    double CalculateStandardDeviation(const std::vector<double>& values, double mean) const;
    std::vector<double> FilterOutliers(const std::vector<double>& values, double std_threshold) const;
    uint256 GenerateInviteId(const CPubKey& user, int64_t timestamp) const;
    std::vector<CPubKey> SelectRandomUsers(int count) const;
    
    // User selection helpers
    bool IsUserQualifiedForInvitation(const CPubKey& user) const;
    std::vector<CPubKey> SelectUsersForCurrency(const std::string& currency_code, int count) const;
    std::vector<CPubKey> GetUsersByCurrencyRegion(const std::string& currency_code) const;
    std::vector<CPubKey> GetRegionalUsers(const std::string& currency_code) const;
    std::vector<CPubKey> SelectWeightedRandom(const std::vector<CPubKey>& users, int count, bool allow_duplicates) const;
    
    // Conversion rate tracking
    double GetConversionRate(const std::string& currency_code, MeasurementType type) const;
    void UpdateConversionRate(const std::string& currency_code, MeasurementType type, bool measurement_completed);
    int CalculateInviteCountForTarget(int target_measurements, const std::string& currency_code, MeasurementType type) const;
    
};

/** Global measurement system instance */
extern MeasurementSystem g_measurement_system;

/** The time at which what the node REPORTS is taken (averages, recent
 *  measurements, in commands and in the REST API): the later of the node's
 *  clock and the time of the last block the node applied. A measurement is
 *  dated by its block, and a block may be dated ahead of a node's clock: with
 *  the clock alone, a node would leave out of its reports measurements it has
 *  stored. NOT for anything nodes must agree on: those take the time of a block. */
int64_t ReportTime();
/** The time of the block at the tip of the chain this node has applied (0: none). */
void SetChainTimeForReports(int64_t block_time);

} // namespace OMeasurement

#endif // BITCOIN_MEASUREMENT_MEASUREMENT_SYSTEM_H
