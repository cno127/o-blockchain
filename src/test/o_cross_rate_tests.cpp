// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// The rate between two O currencies.
//
// Rule (decided 12 December 2026): it is the ratio of the two measured water
// prices, each in its own fiat currency, fixed by that rule. The exchange rate
// between the two fiat currencies does not enter:
//
//   1 O_from = (to_water_price / from_water_price) O_to
//
// Water at 1.50 dollars and at 15 pesos: 1 OUSD = 10 OMXN.
//
// Before this rule the code went through a table of fiat exchange rates
// written in the source (14 pairs), so most pairs had no rate at all.
//
// A proposed rate has no margin: the rate is fixed by the rule.
//
// A currency whose fiat currency has disappeared has no water price in that
// fiat any more. Rule (decided 12 December 2026): it exchanges 1:1 with every
// other O currency.

#include <consensus/currency_disappearance_handling.h>
#include <consensus/currency_exchange.h>
#include <consensus/currency_lifecycle.h>
#include <measurement/measurement_system.h>
#include <measurement/o_measurement_db.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/chaintype.h>
#include <util/time.h>

#include <boost/test/unit_test.hpp>

#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace {

constexpr int64_t NOW{1'800'000'000};
constexpr int64_t DAY{24 * 3600};

struct OCrossRateSetup : public BasicTestingSetup {
    std::unique_ptr<OMeasurement::CMeasurementDB> m_previous_db;
    uint8_t m_next_id{1};

    OCrossRateSetup() : BasicTestingSetup{ChainType::REGTEST}
    {
        m_previous_db = std::move(OMeasurement::g_measurement_db);
        OMeasurement::g_measurement_db = std::make_unique<OMeasurement::CMeasurementDB>(1 << 20, /*memory_only=*/true, /*wipe_data=*/false);
        SetMockTime(NOW);
    }
    ~OCrossRateSetup()
    {
        SetMockTime(0);
        OMeasurement::g_measurement_db = std::move(m_previous_db);
    }

    //! `count` water prices for one fiat currency, in hundredths of its unit.
    void AddWater(const std::string& fiat, int64_t hundredths, int count = 5, int64_t when = NOW - 3600)
    {
        for (int i = 0; i < count; ++i) {
            OMeasurement::WaterPriceMeasurement w;
            w.measurement_id = uint256{m_next_id++};
            w.currency_code = fiat;
            w.price = hundredths;
            w.price_per_liter = hundredths;
            w.timestamp = when;
            w.is_validated = true; // a measurement that counts
            BOOST_REQUIRE(OMeasurement::g_measurement_db->WriteWaterPrice(w.measurement_id, w));
        }
    }

    std::optional<double> Rate(const std::string& from, const std::string& to)
    {
        return g_currency_exchange_manager.CalculateOCurrencyExchangeRate(from, to);
    }
};

bool Near(double a, double b) { return std::fabs(a - b) <= 1e-9 * std::fabs(b); }

} // namespace

BOOST_AUTO_TEST_SUITE(o_cross_rate_tests)

BOOST_AUTO_TEST_CASE(the_ratio_itself)
{
    BOOST_CHECK(Near(WaterPriceParityRate(1.50, 15.0), 10.0));   // 1 OUSD = 10 OMXN
    BOOST_CHECK(Near(WaterPriceParityRate(15.0, 1.50), 0.1));    // 1 OMXN = 0.1 OUSD
    BOOST_CHECK(Near(WaterPriceParityRate(1.50, 165.0), 110.0)); // 1 OUSD = 110 OJPY
    BOOST_CHECK(Near(WaterPriceParityRate(1.50, 1.20), 0.8));    // 1 OUSD = 0.80 OEUR
    BOOST_CHECK(Near(WaterPriceParityRate(1.50, 75.0), 50.0));   // 1 OUSD = 50 OINR
    BOOST_CHECK_EQUAL(WaterPriceParityRate(0.0, 15.0), 0.0);
    BOOST_CHECK_EQUAL(WaterPriceParityRate(1.50, 0.0), 0.0);
    BOOST_CHECK_EQUAL(WaterPriceParityRate(-1.0, 15.0), 0.0);
}

BOOST_FIXTURE_TEST_CASE(rate_from_measured_water_prices, OCrossRateSetup)
{
    AddWater("USD", 150);   // 1.50 dollars
    AddWater("MXN", 1500);  // 15 pesos
    AddWater("INR", 7500);  // 75 rupees

    const auto usd_mxn{Rate("OUSD", "OMXN")};
    BOOST_REQUIRE(usd_mxn.has_value());
    BOOST_CHECK(Near(*usd_mxn, 10.0));

    const auto mxn_usd{Rate("OMXN", "OUSD")};
    BOOST_REQUIRE(mxn_usd.has_value());
    BOOST_CHECK(Near(*mxn_usd, 0.1));
    BOOST_CHECK(Near(*usd_mxn * *mxn_usd, 1.0)); // there and back gives 1

    // Three currencies close: USD -> MXN -> INR is USD -> INR.
    const auto mxn_inr{Rate("OMXN", "OINR")};
    const auto usd_inr{Rate("OUSD", "OINR")};
    BOOST_REQUIRE(mxn_inr.has_value() && usd_inr.has_value());
    BOOST_CHECK(Near(*usd_inr, 50.0));
    BOOST_CHECK(Near(*usd_mxn * *mxn_inr, *usd_inr));

    // The general entry point gives the same rate for two O currencies.
    const auto general{g_currency_exchange_manager.GetCurrentExchangeRate("OUSD", "OMXN")};
    BOOST_REQUIRE(general.has_value());
    BOOST_CHECK(Near(*general, 10.0));
}

BOOST_FIXTURE_TEST_CASE(no_fiat_exchange_rate_is_needed, OCrossRateSetup)
{
    // A pair the old table of fiat rates did not hold.
    AddWater("MXN", 1500);
    AddWater("INR", 7500);
    const auto rate{Rate("OMXN", "OINR")};
    BOOST_REQUIRE(rate.has_value());
    BOOST_CHECK(Near(*rate, 5.0));
}

BOOST_FIXTURE_TEST_CASE(same_currency_is_one, OCrossRateSetup)
{
    const auto rate{Rate("OUSD", "OUSD")}; // no measurement needed
    BOOST_REQUIRE(rate.has_value());
    BOOST_CHECK_EQUAL(*rate, 1.0);
}

BOOST_FIXTURE_TEST_CASE(no_rate_without_water_prices, OCrossRateSetup)
{
    BOOST_CHECK(!Rate("OUSD", "OMXN").has_value());          // nothing measured
    AddWater("USD", 150);
    BOOST_CHECK(!Rate("OUSD", "OMXN").has_value());          // one side only
    BOOST_CHECK(!Rate("OMXN", "OUSD").has_value());
    AddWater("MXN", 1500, /*count=*/2);
    BOOST_CHECK(!Rate("OUSD", "OMXN").has_value());          // too few to be significant
    AddWater("EUR", 120, /*count=*/5, /*when=*/NOW - 8 * DAY);
    BOOST_CHECK(!Rate("OUSD", "OEUR").has_value());          // older than the window
    BOOST_CHECK(!Rate("USD", "OMXN").has_value());           // not two O currencies
}

BOOST_FIXTURE_TEST_CASE(a_proposed_rate_is_judged_against_the_rule, OCrossRateSetup)
{
    AddWater("USD", 150);
    AddWater("MXN", 1500);
    auto& manager{g_currency_exchange_manager};
    BOOST_CHECK(manager.ValidateExchangeRate("OUSD", "OMXN", 10.0));
    // Fixed by rule: no margin.
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OMXN", 10.05));     // half a percent off
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OMXN", 9.95));
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OMXN", 10.000001)); // the smallest step a transaction can carry
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OMXN", 9.999999));
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OMXN", 10.2));
    BOOST_CHECK(manager.ValidateExchangeRate("OMXN", "OUSD", 0.1));
    BOOST_CHECK(!manager.ValidateExchangeRate("OMXN", "OUSD", 0.100001));
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OMXN", 1.75));  // a rate through the fiat market
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OINR", 50.0));  // no water price for INR
}

// A rate that does not end after six decimals: the one a transaction can
// carry is the rule's rate written with six decimals.
BOOST_FIXTURE_TEST_CASE(the_rule_rate_as_a_transaction_carries_it, OCrossRateSetup)
{
    AddWater("USD", 150);
    AddWater("EUR", 50); // 0.50 / 1.50 = 0.3333...
    auto& manager{g_currency_exchange_manager};
    BOOST_CHECK(manager.ValidateExchangeRate("OUSD", "OEUR", 333333 / 1000000.0));
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OEUR", 333334 / 1000000.0));
    BOOST_CHECK(!manager.ValidateExchangeRate("OUSD", "OEUR", 333332 / 1000000.0));
    BOOST_CHECK(manager.ValidateExchangeRate("OEUR", "OUSD", 3.0));

    BOOST_CHECK(IsRuleRate(0.8, 1.20 / 1.50));
    BOOST_CHECK(IsRuleRate(110.0, 165.0 / 1.50));
    BOOST_CHECK(!IsRuleRate(0.0, 0.0));
    BOOST_CHECK(!IsRuleRate(-1.0, -1.0));
}

BOOST_FIXTURE_TEST_CASE(a_currency_without_fiat_exchanges_one_for_one, OCrossRateSetup)
{
    AddWater("USD", 150);
    AddWater("MXN", 1500);
    BOOST_REQUIRE(Near(Rate("OUSD", "OMXN").value(), 10.0));
    // Before its fiat disappears, OZZB has no water price: no rate.
    BOOST_CHECK(!Rate("OZZB", "OUSD").has_value());

    g_currency_lifecycle_manager.ConvertToOOnly("OZZB", "its fiat currency disappeared", /*height=*/100);
    BOOST_REQUIRE(Rate("OZZB", "OUSD").has_value());
    BOOST_CHECK_EQUAL(Rate("OZZB", "OUSD").value(), 1.0);
    BOOST_CHECK_EQUAL(Rate("OUSD", "OZZB").value(), 1.0);
    BOOST_CHECK_EQUAL(Rate("OZZB", "OMXN").value(), 1.0);
    BOOST_CHECK_EQUAL(Rate("OZZB", "OINR").value(), 1.0); // even with a currency nobody measured yet
    // The other pairs keep the ratio of water prices.
    BOOST_CHECK(Near(Rate("OUSD", "OMXN").value(), 10.0));

    auto& manager{g_currency_exchange_manager};
    BOOST_CHECK(manager.ValidateExchangeRate("OZZB", "OUSD", 1.0));
    BOOST_CHECK(!manager.ValidateExchangeRate("OZZB", "OUSD", 1.005));
    BOOST_CHECK(!manager.ValidateExchangeRate("OZZB", "OUSD", 0.666667)); // what the old water prices would give

    // The record may be kept under the fiat code.
    g_currency_lifecycle_manager.ConvertToOOnly("ZZC", "its fiat currency disappeared", /*height=*/100);
    BOOST_CHECK_EQUAL(Rate("OZZC", "OUSD").value(), 1.0);

    // The fallback table gives the same answer, and no 1:1 against a fiat currency.
    auto& handler{g_currency_disappearance_handler};
    BOOST_CHECK_EQUAL(handler.CalculateFallbackExchangeRate("OZZB", "OUSD").value(), 1.0);
    BOOST_CHECK_EQUAL(handler.CalculateFallbackExchangeRate("OUSD", "OZZB").value(), 1.0);
    const auto against_fiat{handler.CalculateFallbackExchangeRate("OZZB", "USD")};
    BOOST_CHECK(!against_fiat.has_value()); // no rule gives a rate against a fiat currency

    g_currency_lifecycle_manager.ClearAllData();
    BOOST_CHECK(!Rate("OZZB", "OUSD").has_value());
}

BOOST_AUTO_TEST_CASE(a_fiat_code_starting_with_o_is_not_an_o_currency)
{
    const auto& manager{g_currency_exchange_manager};
    BOOST_CHECK(manager.IsOCurrency("OUSD"));
    BOOST_CHECK(manager.IsOCurrency("OOMR"));  // the O currency of the Omani rial
    BOOST_CHECK(!manager.IsOCurrency("OMR"));  // the Omani rial itself
    BOOST_CHECK(!manager.IsOCurrency("USD"));
    BOOST_CHECK(!manager.IsOCurrency("O"));
    BOOST_CHECK(!manager.IsOCurrency("Ousd"));
    BOOST_CHECK(!manager.IsOCurrency("OUSDX"));
}

BOOST_AUTO_TEST_SUITE_END()
