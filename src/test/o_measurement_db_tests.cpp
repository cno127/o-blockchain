// Copyright (c) 2025 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <measurement/o_measurement_db.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>
#include <measurement/measurement_system.h>
#include <streams.h>
#include <test/util/setup_common.h>
#include <hash.h>
#include <boost/test/unit_test.hpp>

#include <limits>
#include <util/strencodings.h>
#include <uint256.h>

using namespace OMeasurement;

// Helper to create unique uint256 for testing
static uint256 MakeTestUint256(int id) {
    uint256 result;
    result.SetNull();
    *(reinterpret_cast<int*>(result.begin())) = id;
    return result;
}

BOOST_FIXTURE_TEST_SUITE(o_measurement_db_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(measurement_db_water_price_write_read)
{
    // Create temporary database
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false); // 2MB cache, memory-only
    
    // Create test water price measurement
    WaterPriceMeasurement measurement;
    measurement.measurement_id = uint256{"1234567890abcdef1234567890abcdef1234567890abcdef1234567890abcdef"};
    measurement.currency_code = "USD";
    measurement.price = 150; // $1.50 in cents
    measurement.volume = 1.0; // 1.0 liters
    measurement.volume_unit = "L";
    measurement.price_per_liter = 150;
    measurement.location = "New York, USA";
    measurement.timestamp = 1234567890;
    measurement.block_height = 100;
    measurement.is_validated = true;
    measurement.confidence_score = 0.95;
    measurement.source = MeasurementSource::USER_ONLINE;
    
    // Write measurement
    BOOST_CHECK(db->WriteWaterPrice(measurement.measurement_id, measurement));
    
    // Read back
    auto read = db->ReadWaterPrice(measurement.measurement_id);
    BOOST_CHECK(read.has_value());
    BOOST_CHECK_EQUAL(read->currency_code, "USD");
    BOOST_CHECK_EQUAL(read->price, 150);
    BOOST_CHECK_CLOSE(read->volume, 1.0, 0.0001);
    BOOST_CHECK_EQUAL(read->volume_unit, "L");
    BOOST_CHECK_CLOSE(read->confidence_score, 0.95, 0.0001);
    BOOST_CHECK(read->source == MeasurementSource::USER_ONLINE);
}

BOOST_AUTO_TEST_CASE(measurement_db_exchange_rate_write_read)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    
    // Create test exchange rate measurement
    ExchangeRateMeasurement measurement;
    measurement.measurement_id = uint256{"abcdef1234567890abcdef1234567890abcdef1234567890abcdef1234567890"};
    measurement.from_currency = "OUSD";
    measurement.to_currency = "USD";
    measurement.exchange_rate = 1.25;
    measurement.location = "Paris, France";
    measurement.timestamp = 1234567890;
    measurement.block_height = 150;
    measurement.is_validated = true;
    measurement.source = MeasurementSource::BOT_ONLINE;
    
    // Write measurement
    BOOST_CHECK(db->WriteExchangeRate(measurement.measurement_id, measurement));
    
    // Read back
    auto read = db->ReadExchangeRate(measurement.measurement_id);
    BOOST_CHECK(read.has_value());
    BOOST_CHECK_EQUAL(read->from_currency, "OUSD");
    BOOST_CHECK_EQUAL(read->to_currency, "USD");
    BOOST_CHECK_CLOSE(read->exchange_rate, 1.25, 0.0001);
    BOOST_CHECK(read->source == MeasurementSource::BOT_ONLINE);
}

BOOST_AUTO_TEST_CASE(measurement_db_double_serialization)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    
    // Test various double values in water price measurements
    std::vector<double> test_volumes = {0.5, 0.95, 1.0, 1.5, 33.8};
    std::vector<double> test_confidence = {0.0, 0.5, 0.95, 0.999999, 1.0};
    
    for (size_t i = 0; i < test_volumes.size(); i++) {
        WaterPriceMeasurement m;
        m.measurement_id = MakeTestUint256(1000 + i);
        m.volume = test_volumes[i];
        m.confidence_score = test_confidence[i % test_confidence.size()];
        
        BOOST_CHECK(db->WriteWaterPrice(m.measurement_id, m));
        
        auto read = db->ReadWaterPrice(m.measurement_id);
        BOOST_CHECK(read.has_value());
        BOOST_CHECK_CLOSE(read->volume, test_volumes[i], 0.0001);
        BOOST_CHECK_CLOSE(read->confidence_score, test_confidence[i % test_confidence.size()], 0.0001);
    }
    
    // Test exchange rate double serialization
    std::vector<double> test_rates = {0.5, 1.0, 1.25, 1.5, 100.123456};
    
    for (size_t i = 0; i < test_rates.size(); i++) {
        ExchangeRateMeasurement m;
        m.measurement_id = MakeTestUint256(2000 + i);
        m.exchange_rate = test_rates[i];
        
        BOOST_CHECK(db->WriteExchangeRate(m.measurement_id, m));
        
        auto read = db->ReadExchangeRate(m.measurement_id);
        BOOST_CHECK(read.has_value());
        BOOST_CHECK_CLOSE(read->exchange_rate, test_rates[i], 0.0001);
    }
}

BOOST_AUTO_TEST_CASE(measurement_db_daily_average)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    
    // Create daily average
    DailyAverage avg;
    avg.currency_code = "USD";
    avg.date = "2025-10-19";
    avg.avg_water_price = 1.5;
    avg.avg_exchange_rate = 1.25;
    avg.measurement_count = 25;
    avg.std_deviation = 0.15;
    avg.is_stable = true;
    avg.block_height = 1000;
    avg.confidence_level = ConfidenceLevel::HIGH_CONFIDENCE;
    avg.is_statistically_significant = true;
    
    // Write daily average
    BOOST_CHECK(db->WriteDailyAverage("USD", "2025-10-19", avg));
    
    // Read back
    auto read = db->ReadDailyAverage("USD", "2025-10-19");
    BOOST_CHECK(read.has_value());
    BOOST_CHECK_EQUAL(read->currency_code, "USD");
    BOOST_CHECK_EQUAL(read->date, "2025-10-19");
    BOOST_CHECK_CLOSE(read->avg_water_price, 1.5, 0.0001);
    BOOST_CHECK_CLOSE(read->avg_exchange_rate, 1.25, 0.0001);
    BOOST_CHECK_CLOSE(read->std_deviation, 0.15, 0.0001);
    BOOST_CHECK(read->confidence_level == ConfidenceLevel::HIGH_CONFIDENCE);
}

BOOST_AUTO_TEST_CASE(measurement_db_validated_url)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    
    // Create validated URL
    ValidatedURL url;
    url.url_id = uint256{"1111111111111111111111111111111111111111111111111111111111111111"};
    url.url = "https://example.com/water-price";
    url.type = MeasurementType::WATER_PRICE;
    url.currency_code = "USD";
    url.last_checked = 1234567890;
    url.is_active = true;
    url.reliability_score = 0.98;
    url.validation_count = 50;
    url.block_height = 200;
    
    // Write URL
    BOOST_CHECK(db->WriteValidatedURL(url.url_id, url));
    
    // Read back
    auto read = db->ReadValidatedURL(url.url_id);
    BOOST_CHECK(read.has_value());
    BOOST_CHECK_EQUAL(read->url, "https://example.com/water-price");
    BOOST_CHECK(read->type == MeasurementType::WATER_PRICE);
    BOOST_CHECK_CLOSE(read->reliability_score, 0.98, 0.0001);
    BOOST_CHECK_EQUAL(read->validation_count, 50);
}

BOOST_AUTO_TEST_CASE(measurement_db_measurement_invite)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    
    // Create invite
    MeasurementInvite invite;
    invite.invite_id = uint256{"2222222222222222222222222222222222222222222222222222222222222222"};
    invite.type = MeasurementType::WATER_PRICE;
    invite.currency_code = "EUR";
    invite.created_at = 1234567890;
    invite.expires_at = 1234567890 + 86400 * 7; // 7 days
    invite.is_used = false;
    invite.is_expired = false;
    invite.block_height = 300;
    
    // Write invite
    BOOST_CHECK(db->WriteInvite(invite.invite_id, invite));
    
    // Read back
    auto read = db->ReadInvite(invite.invite_id);
    BOOST_CHECK(read.has_value());
    BOOST_CHECK(read->type == MeasurementType::WATER_PRICE);
    BOOST_CHECK_EQUAL(read->currency_code, "EUR");
    BOOST_CHECK_EQUAL(read->is_used, false);
    BOOST_CHECK_EQUAL(read->is_expired, false);
}

BOOST_AUTO_TEST_CASE(measurement_db_confidence_level_serialization)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    
    // Test all confidence levels
    std::vector<ConfidenceLevel> levels = {
        ConfidenceLevel::INSUFFICIENT_DATA,
        ConfidenceLevel::LOW_CONFIDENCE,
        ConfidenceLevel::HIGH_CONFIDENCE,
        ConfidenceLevel::VERY_HIGH_CONFIDENCE
    };
    
    for (size_t i = 0; i < levels.size(); i++) {
        DailyAverage avg;
        avg.currency_code = "TEST";
        avg.date = "2025-10-" + std::to_string(10 + i);
        avg.confidence_level = levels[i];
        
        BOOST_CHECK(db->WriteDailyAverage("TEST", "2025-10-" + std::to_string(10 + i), avg));
        
        auto read = db->ReadDailyAverage("TEST", "2025-10-" + std::to_string(10 + i));
        BOOST_CHECK(read.has_value());
        BOOST_CHECK(read->confidence_level == levels[i]);
    }
}

BOOST_AUTO_TEST_CASE(measurement_db_get_recent_averages)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    
    // Write multiple daily averages for USD
    for (int i = 0; i < 30; i++) {
        DailyAverage avg;
        avg.currency_code = "USD";
        avg.date = "2025-10-" + std::to_string(1 + i);
        avg.avg_water_price = 1.5 + (i * 0.01);
        
        db->WriteDailyAverage("USD", "2025-10-" + std::to_string(1 + i), avg);
    }
    
    // Get recent averages
    auto averages = db->GetRecentDailyAverages("USD", 30);
    BOOST_CHECK(averages.size() > 0);
    
    // Verify they're all USD
    for (const auto& avg : averages) {
        BOOST_CHECK_EQUAL(avg.currency_code, "USD");
    }
}

BOOST_AUTO_TEST_CASE(measurement_db_erase_operations)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    
    // Create and write measurement
    WaterPriceMeasurement m;
    m.measurement_id = uint256{"3333333333333333333333333333333333333333333333333333333333333333"};
    BOOST_CHECK(db->WriteWaterPrice(m.measurement_id, m));
    BOOST_CHECK(db->ReadWaterPrice(m.measurement_id).has_value());
    
    // Erase
    BOOST_CHECK(db->EraseWaterPrice(m.measurement_id));
    
    // Verify removed
    BOOST_CHECK(!db->ReadWaterPrice(m.measurement_id).has_value());
}

// ===== Range queries (two-model review, 13 December 2026) =====
// Every block asks, for every currency, for the measurements of the last seven
// days. Each such query read and decoded every record of the table.

static WaterPriceMeasurement RangeWater(int n, const std::string& currency, int64_t when)
{
    WaterPriceMeasurement m;
    m.measurement_id = MakeTestUint256(n);
    m.currency_code = currency;
    m.price = 1'500'000 + n;
    m.price_per_liter = m.price;
    m.volume = 1.0;
    m.volume_unit = "L";
    m.timestamp = when;
    return m;
}

static ExchangeRateMeasurement RangeRate(int n, const std::string& from, const std::string& to, int64_t when)
{
    ExchangeRateMeasurement m;
    m.measurement_id = MakeTestUint256(n);
    m.from_currency = from;
    m.to_currency = to;
    m.exchange_rate = 1.5;
    m.timestamp = when;
    return m;
}

BOOST_AUTO_TEST_CASE(a_range_query_reads_only_its_own_records)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    for (int i = 0; i < 300; ++i) {
        const auto w{RangeWater(i + 1, "USD", 1000 + i)};
        BOOST_REQUIRE(db->WriteWaterPrice(w.measurement_id, w));
        const auto e{RangeRate(i + 1, "OUSD", "USD", 1000 + i)};
        BOOST_REQUIRE(db->WriteExchangeRate(e.measurement_id, e));
    }
    for (int i = 0; i < 3; ++i) {
        const auto w{RangeWater(1000 + i, "ISK", 5000 + i)};
        BOOST_REQUIRE(db->WriteWaterPrice(w.measurement_id, w));
    }
    for (int i = 0; i < 2; ++i) {
        const auto e{RangeRate(1000 + i, "OISK", "ISK", 5000 + i)};
        BOOST_REQUIRE(db->WriteExchangeRate(e.measurement_id, e));
    }

    // Another currency's 300 records are not read.
    uint64_t before{db->RangeRecordsRead()};
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("ISK", 5000, 5002).size(), 3U);
    BOOST_CHECK_EQUAL(db->RangeRecordsRead() - before, 3U);

    // Nor the records of the same currency outside the window.
    before = db->RangeRecordsRead();
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 1290, 1299).size(), 10U);
    BOOST_CHECK_EQUAL(db->RangeRecordsRead() - before, 10U);

    // Nor those after the window: the reading stops at its end.
    before = db->RangeRecordsRead();
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 1000, 1004).size(), 5U);
    BOOST_CHECK_EQUAL(db->RangeRecordsRead() - before, 5U);

    before = db->RangeRecordsRead();
    BOOST_CHECK_EQUAL(db->GetExchangeRatesInRange("OISK", "ISK", 5000, 5001).size(), 2U);
    BOOST_CHECK_EQUAL(db->RangeRecordsRead() - before, 2U);

    before = db->RangeRecordsRead();
    BOOST_CHECK_EQUAL(db->GetExchangeRatesInRange("OUSD", "USD", 1000, 1004).size(), 5U);
    BOOST_CHECK_EQUAL(db->RangeRecordsRead() - before, 5U);
}

// The answers are the ones a filter over every record gives, in the same order
// (by record id), whatever the window: its two ends included, an empty window,
// times before 1970, currencies whose codes start alike.
BOOST_AUTO_TEST_CASE(a_range_query_returns_what_a_full_filter_returns)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    const std::vector<std::string> currencies{"USD", "EUR", "US", "USDX"};
    std::vector<WaterPriceMeasurement> water;
    std::vector<ExchangeRateMeasurement> rates;
    for (int i = 0; i < 400; ++i) {
        const int64_t when{(static_cast<int64_t>(i) * 7919) % 500 - 20};
        water.push_back(RangeWater(i + 1, currencies[i % 4], when));
        BOOST_REQUIRE(db->WriteWaterPrice(water.back().measurement_id, water.back()));
        rates.push_back(RangeRate(i + 1, "O" + currencies[i % 4], currencies[(i / 4) % 4], when));
        BOOST_REQUIRE(db->WriteExchangeRate(rates.back().measurement_id, rates.back()));
    }
    const std::vector<std::pair<int64_t, int64_t>> windows{{0, 499}, {-20, -1}, {-1000, 1000}, {100, 100}, {250, 300}, {300, 250}, {479, 479}, {480, 9000}};
    for (const auto& [start, end] : windows) {
        for (const auto& currency : currencies) {
            std::vector<uint256> expected;
            for (const auto& m : water) {
                if (m.currency_code == currency && m.timestamp >= start && m.timestamp <= end) expected.push_back(m.measurement_id);
            }
            std::sort(expected.begin(), expected.end());
            std::vector<uint256> got;
            for (const auto& m : db->GetWaterPricesInRange(currency, start, end)) got.push_back(m.measurement_id);
            BOOST_CHECK_MESSAGE(got == expected, "water " << currency << " " << start << ".." << end << ": " << got.size() << " records, expected " << expected.size());

            for (const auto& to : currencies) {
                std::vector<uint256> expected_rates;
                for (const auto& m : rates) {
                    if (m.from_currency == "O" + currency && m.to_currency == to && m.timestamp >= start && m.timestamp <= end) expected_rates.push_back(m.measurement_id);
                }
                std::sort(expected_rates.begin(), expected_rates.end());
                std::vector<uint256> got_rates;
                for (const auto& m : db->GetExchangeRatesInRange("O" + currency, to, start, end)) got_rates.push_back(m.measurement_id);
                BOOST_CHECK_MESSAGE(got_rates == expected_rates, "rate O" << currency << "/" << to << " " << start << ".." << end << ": " << got_rates.size() << " records, expected " << expected_rates.size());
            }
        }
    }
}

// A record written again with another time or currency is found where it now
// belongs and nowhere else; an erased record is found nowhere; and a database
// emptied again holds what a new one holds.
BOOST_AUTO_TEST_CASE(a_range_query_follows_a_rewrite_and_an_erase)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    const uint256 empty{db->GetStateHash()};

    auto w{RangeWater(1, "USD", 100)};
    BOOST_REQUIRE(db->WriteWaterPrice(w.measurement_id, w));
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 0, 200).size(), 1U);
    w.timestamp = 900;
    BOOST_REQUIRE(db->WriteWaterPrice(w.measurement_id, w));
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 0, 200).size(), 0U);
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 800, 1000).size(), 1U);
    w.currency_code = "EUR";
    BOOST_REQUIRE(db->WriteWaterPrice(w.measurement_id, w));
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 0, 1000).size(), 0U);
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("EUR", 0, 1000).size(), 1U);

    auto e{RangeRate(2, "OUSD", "USD", 100)};
    BOOST_REQUIRE(db->WriteExchangeRate(e.measurement_id, e));
    e.timestamp = 900;
    BOOST_REQUIRE(db->WriteExchangeRate(e.measurement_id, e));
    BOOST_CHECK_EQUAL(db->GetExchangeRatesInRange("OUSD", "USD", 0, 200).size(), 0U);
    BOOST_CHECK_EQUAL(db->GetExchangeRatesInRange("OUSD", "USD", 800, 1000).size(), 1U);

    BOOST_REQUIRE(db->EraseWaterPrice(w.measurement_id));
    BOOST_REQUIRE(db->EraseExchangeRate(e.measurement_id));
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("EUR", 0, 1000).size(), 0U);
    BOOST_CHECK_EQUAL(db->GetExchangeRatesInRange("OUSD", "USD", 0, 1000).size(), 0U);
    BOOST_CHECK(db->GetStateHash() == empty);
}

// A database written before the index existed gets it when it is opened.
BOOST_AUTO_TEST_CASE(an_older_database_gets_its_index_when_opened)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    for (int i = 0; i < 5; ++i) {
        const auto w{RangeWater(i + 1, "USD", 100 + i)};
        BOOST_REQUIRE(db->WriteWaterPrice(w.measurement_id, w));
        const auto e{RangeRate(i + 1, "OUSD", "USD", 100 + i)};
        BOOST_REQUIRE(db->WriteExchangeRate(e.measurement_id, e));
    }
    const uint256 with_index{db->GetStateHash()};

    db->DropRangeIndexForTest(); // the records are there, the index is not
    BOOST_CHECK(db->GetStateHash() != with_index);
    BOOST_CHECK_EQUAL(db->GetWaterPriceCount(), 5U);
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 0, 1000).size(), 0U);

    db->EnsureRangeIndex(); // what opening the database does
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 0, 1000).size(), 5U);
    BOOST_CHECK_EQUAL(db->GetExchangeRatesInRange("OUSD", "USD", 0, 1000).size(), 5U);
    BOOST_CHECK(db->GetStateHash() == with_index);

    db->EnsureRangeIndex(); // a second time changes nothing
    BOOST_CHECK(db->GetStateHash() == with_index);
}

// Pruning old measurements takes their index keys with them.
BOOST_AUTO_TEST_CASE(pruning_old_measurements_leaves_no_index_behind)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    const uint256 empty{db->GetStateHash()};
    for (int i = 0; i < 5; ++i) {
        const auto w{RangeWater(i + 1, "USD", 100 + i)};
        BOOST_REQUIRE(db->WriteWaterPrice(w.measurement_id, w));
        const auto e{RangeRate(i + 1, "OUSD", "USD", 100 + i)};
        BOOST_REQUIRE(db->WriteExchangeRate(e.measurement_id, e));
    }
    BOOST_REQUIRE(db->PruneOldMeasurements(/*cutoff_timestamp=*/103)); // the three oldest of each go
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", 0, 1000).size(), 2U);
    BOOST_CHECK_EQUAL(db->GetExchangeRatesInRange("OUSD", "USD", 0, 1000).size(), 2U);
    BOOST_REQUIRE(db->PruneOldMeasurements(/*cutoff_timestamp=*/1000));
    BOOST_CHECK_EQUAL(db->GetWaterPriceCount(), 0U);
    BOOST_CHECK(db->GetStateHash() == empty);
}

// ---------------------------------------------------------------------------
// A stored exchange rate is read back as it was written.
//
// A rate arrives as a whole number of millionths, is kept in memory as a
// decimal number and written as a whole number again. The writing cut the
// decimals instead of rounding: 0.001005 was written 1004, and a record read
// and written back (a validation does that) lost one more unit each time
// (independent review of 13 December 2026).
// ---------------------------------------------------------------------------
namespace {
template <typename Record>
Record ReadBack(const Record& record)
{
    DataStream stream;
    stream << record;
    Record back;
    stream >> back;
    return back;
}
} // namespace

BOOST_AUTO_TEST_CASE(a_stored_rate_is_read_back_as_it_was_written)
{
    // Every rate from 0.000001 to 0.2, then large ones up to the ceiling of 10^15 millionths.
    std::vector<int64_t> millionths;
    for (int64_t x{1}; x <= 200'000; ++x) millionths.push_back(x);
    for (const int64_t x : {int64_t{1'000'000'000'000'000}, int64_t{999'999'999'999'999}, int64_t{123'456'789'012'345},
                            int64_t{33'333'333'333'333}, int64_t{1'000'000'000'001}}) millionths.push_back(x);
    size_t changed{0}, drifting{0};
    int64_t first_changed{0};
    for (const int64_t x : millionths) {
        ExchangeRateMeasurement m;
        m.exchange_rate = static_cast<double>(x) / 1000000.0; // as the node makes it from the message
        const auto once{ReadBack(m)};
        const auto twice{ReadBack(once)};
        if (once.exchange_rate != m.exchange_rate) {
            if (changed++ == 0) first_changed = x;
        }
        if (twice.exchange_rate != once.exchange_rate) ++drifting;
    }
    BOOST_CHECK_MESSAGE(changed == 0, changed << " of " << millionths.size() << " rates are not read back as written (the first: " << first_changed << " millionths)");
    BOOST_CHECK_MESSAGE(drifting == 0, drifting << " rates change again when the record is read and written a second time");

    // The size of a container, kept for display: every size from 0.001 to 40 (33.8 fl oz is 33.800).
    size_t volumes_changed{0};
    for (int64_t thousandths{1}; thousandths <= 40'000; ++thousandths) {
        WaterPriceMeasurement m;
        m.volume = static_cast<double>(thousandths) / 1000.0;
        if (ReadBack(m).volume != m.volume) ++volumes_changed;
    }
    BOOST_CHECK_MESSAGE(volumes_changed == 0, volumes_changed << " of 40,000 container sizes are not read back as written");

    // The confidence of a record, written the same way: every millionth from 0 to 0.2.
    size_t confidences_changed{0};
    for (int64_t x{0}; x <= 200'000; ++x) {
        WaterPriceMeasurement m;
        m.confidence_score = static_cast<double>(x) / 1000000.0;
        if (ReadBack(m).confidence_score != m.confidence_score) ++confidences_changed;
    }
    BOOST_CHECK_MESSAGE(confidences_changed == 0, confidences_changed << " of 200,001 confidence values are not read back as written");
}

// ---------------------------------------------------------------------------
// The index of the invitations by date: how many invitations of one kind were
// made for a currency in a window of time.
// ---------------------------------------------------------------------------

namespace {
MeasurementInvite DatedInvite(int n, MeasurementType type, const std::string& currency, int64_t when)
{
    MeasurementInvite invite;
    invite.invite_id = (HashWriter{} << std::string{"dated invite"} << n).GetSHA256();
    invite.type = type;
    invite.currency_code = currency;
    invite.created_at = when;
    invite.expires_at = when + 1000;
    return invite;
}
} // namespace

BOOST_AUTO_TEST_CASE(invitations_are_counted_by_kind_currency_and_date)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    const uint256 empty{db->GetStateHash()};
    const auto water{MeasurementType::WATER_PRICE};
    const auto rate{MeasurementType::EXCHANGE_RATE};
    const auto count{[&](MeasurementType type, const std::string& currency, int64_t from, int64_t to) {
        return db->CountInvitesInRange(type, currency, from, to);
    }};
    BOOST_CHECK_EQUAL(count(water, "USD", 0, 1000), 0U);

    for (int n = 0; n < 10; ++n) { // dated 100, 110, ... 190
        const auto invite{DatedInvite(n, water, "USD", 100 + 10 * n)};
        BOOST_REQUIRE(db->WriteInvite(invite.invite_id, invite));
    }
    const auto other_kind{DatedInvite(50, rate, "USD", 150)};
    const auto other_currency{DatedInvite(51, water, "EUR", 150)};
    const auto longer_code{DatedInvite(52, water, "USDT", 150)};
    const auto before_1970{DatedInvite(53, water, "USD", -5)};
    for (const auto& invite : {other_kind, other_currency, longer_code, before_1970}) BOOST_REQUIRE(db->WriteInvite(invite.invite_id, invite));

    BOOST_CHECK_EQUAL(count(water, "USD", 0, 1000), 10U);
    BOOST_CHECK_EQUAL(count(water, "USD", -10, 1000), 11U);  // a date before 1970 sorts before, not after
    BOOST_CHECK_EQUAL(count(water, "USD", 100, 190), 10U);   // both ends included
    BOOST_CHECK_EQUAL(count(water, "USD", 101, 189), 8U);
    BOOST_CHECK_EQUAL(count(water, "USD", 150, 150), 1U);
    BOOST_CHECK_EQUAL(count(water, "USD", 151, 159), 0U);
    BOOST_CHECK_EQUAL(count(water, "USD", 191, 1000), 0U);
    BOOST_CHECK_EQUAL(count(rate, "USD", 0, 1000), 1U);
    BOOST_CHECK_EQUAL(count(water, "EUR", 0, 1000), 1U);
    BOOST_CHECK_EQUAL(count(water, "USDT", 0, 1000), 1U);
    BOOST_CHECK_EQUAL(count(water, "US", 0, 1000), 0U);
    BOOST_CHECK_EQUAL(count(rate, "EUR", 0, 1000), 0U);

    // An invitation that has served is still an invitation that was made.
    const auto third{DatedInvite(3, water, "USD", 130)};
    BOOST_REQUIRE(db->MarkInviteUsed(third.invite_id));
    BOOST_CHECK_EQUAL(count(water, "USD", 0, 1000), 10U);
    // Written again with another date, another kind: counted where it now is, and only there.
    auto moved{third};
    moved.created_at = 500;
    BOOST_REQUIRE(db->WriteInvite(moved.invite_id, moved));
    BOOST_CHECK_EQUAL(count(water, "USD", 100, 190), 9U);
    BOOST_CHECK_EQUAL(count(water, "USD", 500, 500), 1U);
    moved.type = rate;
    BOOST_REQUIRE(db->WriteInvite(moved.invite_id, moved));
    BOOST_CHECK_EQUAL(count(water, "USD", 0, 1000), 9U);
    BOOST_CHECK_EQUAL(count(rate, "USD", 0, 1000), 2U);

    // Erased: nothing is left behind.
    BOOST_REQUIRE(db->EraseInvite(moved.invite_id));
    BOOST_CHECK_EQUAL(count(rate, "USD", 0, 1000), 1U);
    for (int n = 0; n < 10; ++n) BOOST_REQUIRE(db->EraseInvite(DatedInvite(n, water, "USD", 0).invite_id));
    for (const auto& invite : {other_kind, other_currency, longer_code, before_1970}) BOOST_REQUIRE(db->EraseInvite(invite.invite_id));
    BOOST_CHECK_EQUAL(count(water, "USD", -10, 1000), 0U);
    BOOST_CHECK(db->GetStateHash() == empty);
}

BOOST_AUTO_TEST_CASE(an_older_database_gets_its_invitation_index_when_opened)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    for (int n = 0; n < 5; ++n) {
        const auto invite{DatedInvite(n, MeasurementType::WATER_PRICE, "USD", 100 + n)};
        BOOST_REQUIRE(db->WriteInvite(invite.invite_id, invite));
    }
    const uint256 with_index{db->GetStateHash()};

    BOOST_CHECK_EQUAL(db->EnsureInviteIndex(), 0U); // the index was kept by every write
    db->DropInviteIndexForTest(); // the invitations are there, the index is not
    BOOST_CHECK(db->GetStateHash() != with_index);
    BOOST_CHECK_EQUAL(db->GetInviteCount(), 5U);
    BOOST_CHECK_EQUAL(db->CountInvitesInRange(MeasurementType::WATER_PRICE, "USD", 0, 1000), 0U);

    BOOST_CHECK_EQUAL(db->EnsureInviteIndex(), 5U); // what opening the database does
    BOOST_CHECK_EQUAL(db->CountInvitesInRange(MeasurementType::WATER_PRICE, "USD", 0, 1000), 5U);
    BOOST_CHECK(db->GetStateHash() == with_index);
    BOOST_CHECK_EQUAL(db->EnsureInviteIndex(), 0U); // built once: a second opening reads nothing
    BOOST_CHECK(db->GetStateHash() == with_index);
}

BOOST_AUTO_TEST_CASE(invitations_written_together_or_pruned_keep_the_index_right)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    const uint256 empty{db->GetStateHash()};
    std::vector<std::pair<uint256, MeasurementInvite>> together;
    for (int n = 0; n < 6; ++n) {
        const auto invite{DatedInvite(n, MeasurementType::EXCHANGE_RATE, "MXN", 100 + n)}; // each ends 1,000 later
        together.emplace_back(invite.invite_id, invite);
    }
    BOOST_REQUIRE(db->BatchWriteInvites(together));
    BOOST_CHECK_EQUAL(db->CountInvitesInRange(MeasurementType::EXCHANGE_RATE, "MXN", 0, 1000), 6U);
    BOOST_REQUIRE(db->MarkInviteUsed(together[5].first));
    // Pruned at 1,102: the one that served (the last), and the two that ended at 1,100 and 1,101.
    BOOST_REQUIRE(db->PruneExpiredInvites(1102));
    BOOST_CHECK_EQUAL(db->GetInviteCount(), 3U);
    BOOST_CHECK_EQUAL(db->CountInvitesInRange(MeasurementType::EXCHANGE_RATE, "MXN", 0, 1000), 3U);
    BOOST_REQUIRE(db->PruneExpiredInvites(5000));
    BOOST_CHECK_EQUAL(db->CountInvitesInRange(MeasurementType::EXCHANGE_RATE, "MXN", 0, 1000), 0U);
    BOOST_CHECK(db->GetStateHash() == empty);
}

// The invitations that have not served, by kind, currency and date.
BOOST_AUTO_TEST_CASE(the_invitations_that_have_not_served_are_counted_apart)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    const uint256 empty{db->GetStateHash()};
    const auto water{MeasurementType::WATER_PRICE};
    const auto open{[&](int64_t from, int64_t to) { return db->CountOpenInvitesInRange(water, "USD", from, to); }};
    const auto made{[&](int64_t from, int64_t to) { return db->CountInvitesInRange(water, "USD", from, to); }};
    std::vector<MeasurementInvite> invites;
    for (int n = 0; n < 10; ++n) invites.push_back(DatedInvite(n, water, "USD", 100 + 10 * n)); // dated 100 ... 190
    for (const auto& invite : invites) BOOST_REQUIRE(db->WriteInvite(invite.invite_id, invite));
    auto served{DatedInvite(20, water, "USD", 150)};
    served.is_used = true;
    BOOST_REQUIRE(db->WriteInvite(served.invite_id, served));
    const auto other_kind{DatedInvite(21, MeasurementType::EXCHANGE_RATE, "USD", 150)};
    const auto other_currency{DatedInvite(22, water, "EUR", 150)};
    BOOST_REQUIRE(db->WriteInvite(other_kind.invite_id, other_kind));
    BOOST_REQUIRE(db->WriteInvite(other_currency.invite_id, other_currency));

    BOOST_CHECK_EQUAL(made(0, 1000), 11U);
    BOOST_CHECK_EQUAL(open(0, 1000), 10U);  // the one that served is not out
    BOOST_CHECK_EQUAL(open(100, 190), 10U); // both ends included
    BOOST_CHECK_EQUAL(open(101, 189), 8U);
    BOOST_CHECK_EQUAL(open(101, std::numeric_limits<int64_t>::max()), 9U);
    BOOST_CHECK_EQUAL(db->CountOpenInvitesInRange(MeasurementType::EXCHANGE_RATE, "USD", 0, 1000), 1U);
    BOOST_CHECK_EQUAL(db->CountOpenInvitesInRange(water, "EUR", 0, 1000), 1U);

    // One serves: it is still an invitation that was made, and no longer out.
    BOOST_REQUIRE(db->MarkInviteUsed(invites[3].invite_id));
    BOOST_CHECK_EQUAL(made(0, 1000), 11U);
    BOOST_CHECK_EQUAL(open(0, 1000), 9U);
    // The block that used it leaves the chain: the record is written back as it was, and it is out again.
    BOOST_REQUIRE(db->WriteInvite(invites[3].invite_id, invites[3]));
    BOOST_CHECK_EQUAL(open(0, 1000), 10U);
    // Written again with another date while out: counted where it now is.
    auto moved{invites[4]};
    moved.created_at = 500;
    moved.expires_at = 1500;
    BOOST_REQUIRE(db->WriteInvite(moved.invite_id, moved));
    BOOST_CHECK_EQUAL(open(100, 190), 9U);
    BOOST_CHECK_EQUAL(open(500, 500), 1U);

    // A database without the index gets both parts when opened.
    const uint256 with_index{db->GetStateHash()};
    db->DropInviteIndexForTest();
    BOOST_CHECK_EQUAL(open(0, 1000), 0U);
    BOOST_CHECK_EQUAL(db->EnsureInviteIndex(), 13U);
    BOOST_CHECK_EQUAL(open(0, 1000), 10U);
    BOOST_CHECK(db->GetStateHash() == with_index);

    // Pruned, erased: nothing left behind.
    BOOST_REQUIRE(db->PruneExpiredInvites(1195)); // those that ended before 1,195, and the one that served
    BOOST_CHECK_EQUAL(open(0, 1000), 1U);         // the one moved to 500
    BOOST_REQUIRE(db->EraseInvite(moved.invite_id));
    BOOST_REQUIRE(db->EraseInvite(other_kind.invite_id));
    BOOST_REQUIRE(db->EraseInvite(other_currency.invite_id));
    BOOST_CHECK(db->GetStateHash() == empty);
}

// The measurements of a window of time are counted from the range index, with
// no record read: the same number as the size of what the range query answers.
BOOST_AUTO_TEST_CASE(measurements_are_counted_from_the_index)
{
    auto db = std::make_unique<CMeasurementDB>(2 << 20, true, false);
    const int64_t t{1'800'000'000};
    const auto water{[&](int n, const std::string& currency, int64_t when) {
        WaterPriceMeasurement m;
        m.measurement_id = MakeTestUint256(7000 + n);
        m.currency_code = currency;
        m.timestamp = when;
        BOOST_REQUIRE(db->WriteWaterPrice(m.measurement_id, m));
        return m.measurement_id;
    }};
    const auto rate{[&](int n, const std::string& from, const std::string& to, int64_t when) {
        ExchangeRateMeasurement m;
        m.measurement_id = MakeTestUint256(8000 + n);
        m.from_currency = from;
        m.to_currency = to;
        m.exchange_rate = 1.0;
        m.timestamp = when;
        BOOST_REQUIRE(db->WriteExchangeRate(m.measurement_id, m));
        return m.measurement_id;
    }};
    for (int n = 0; n < 7; ++n) water(n, "USD", t + n);            // t .. t+6
    for (int n = 0; n < 3; ++n) water(100 + n, "EUR", t + n);
    for (int n = 0; n < 5; ++n) rate(n, "OUSD", "USD", t + n);     // t .. t+4
    for (int n = 0; n < 2; ++n) rate(100 + n, "OEUR", "EUR", t + n);
    rate(200, "USD", "OUSD", t);                                   // the pair the other way round is another pair

    const uint64_t read_before{db->RangeRecordsRead()};
    BOOST_CHECK_EQUAL(db->CountWaterPricesInRange("USD", t, t + 6), 7U);
    BOOST_CHECK_EQUAL(db->CountWaterPricesInRange("USD", t + 1, t + 5), 5U); // both ends included
    BOOST_CHECK_EQUAL(db->CountWaterPricesInRange("USD", t + 7, t + 99), 0U);
    BOOST_CHECK_EQUAL(db->CountWaterPricesInRange("EUR", 0, t + 99), 3U);
    BOOST_CHECK_EQUAL(db->CountWaterPricesInRange("MXN", 0, t + 99), 0U);
    BOOST_CHECK_EQUAL(db->CountExchangeRatesInRange("OUSD", "USD", t, t + 4), 5U);
    BOOST_CHECK_EQUAL(db->CountExchangeRatesInRange("OUSD", "USD", t + 1, t + 3), 3U);
    BOOST_CHECK_EQUAL(db->CountExchangeRatesInRange("OEUR", "EUR", 0, t + 99), 2U);
    BOOST_CHECK_EQUAL(db->CountExchangeRatesInRange("USD", "OUSD", 0, t + 99), 1U);
    BOOST_CHECK_EQUAL(db->CountExchangeRatesInRange("OUSD", "EUR", 0, t + 99), 0U);
    BOOST_CHECK_MESSAGE(db->RangeRecordsRead() == read_before, "records were read to count them");
    // The same numbers as the range queries.
    BOOST_CHECK_EQUAL(db->GetWaterPricesInRange("USD", t + 1, t + 5).size(), 5U);
    BOOST_CHECK_EQUAL(db->GetExchangeRatesInRange("OUSD", "USD", t + 1, t + 3).size(), 3U);

    // The counts follow an erase and a record written again under another date.
    BOOST_REQUIRE(db->EraseWaterPrice(MakeTestUint256(7000)));
    BOOST_CHECK_EQUAL(db->CountWaterPricesInRange("USD", t, t + 6), 6U);
    WaterPriceMeasurement moved{*db->ReadWaterPrice(MakeTestUint256(7001))};
    moved.timestamp = t + 50;
    BOOST_REQUIRE(db->WriteWaterPrice(moved.measurement_id, moved));
    BOOST_CHECK_EQUAL(db->CountWaterPricesInRange("USD", t, t + 6), 5U);
    BOOST_CHECK_EQUAL(db->CountWaterPricesInRange("USD", t + 50, t + 50), 1U);
    BOOST_REQUIRE(db->EraseExchangeRate(MakeTestUint256(8000)));
    BOOST_CHECK_EQUAL(db->CountExchangeRatesInRange("OUSD", "USD", t, t + 4), 4U);
}

BOOST_AUTO_TEST_SUITE_END()

