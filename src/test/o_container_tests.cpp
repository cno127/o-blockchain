// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// The container of a water price measurement: the price of one liter from the
// price paid, in whole numbers, for metric and non-metric containers.
//
// The expected values below were computed apart from the code, with exact
// fractions, from the definitions: a US gallon is 231 cubic inches of 2.54 cm
// (3.785411784 L), an imperial gallon is 4.54609 L, a fluid ounce is 1/128 of
// the first and 1/160 of the second.

#include <key.h>
#include <primitives/o_container.h>
#include <primitives/o_transactions.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <uint256.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <optional>
#include <string>

using namespace OTransactions;

namespace {
constexpr uint8_t L{static_cast<uint8_t>(ContainerUnit::LITER)};
constexpr uint8_t ML{static_cast<uint8_t>(ContainerUnit::MILLILITER)};
constexpr uint8_t US_FLOZ{static_cast<uint8_t>(ContainerUnit::US_FLUID_OUNCE)};
constexpr uint8_t UK_FLOZ{static_cast<uint8_t>(ContainerUnit::UK_FLUID_OUNCE)};
constexpr uint8_t US_PINT{static_cast<uint8_t>(ContainerUnit::US_PINT)};
constexpr uint8_t UK_PINT{static_cast<uint8_t>(ContainerUnit::UK_PINT)};
constexpr uint8_t US_QUART{static_cast<uint8_t>(ContainerUnit::US_QUART)};
constexpr uint8_t UK_QUART{static_cast<uint8_t>(ContainerUnit::UK_QUART)};
constexpr uint8_t US_GAL{static_cast<uint8_t>(ContainerUnit::US_GALLON)};
constexpr uint8_t UK_GAL{static_cast<uint8_t>(ContainerUnit::UK_GALLON)};

int64_t PerLiter(int64_t price, int64_t quantity, uint8_t unit)
{
    const auto value{PricePerLiter(price, quantity, unit)};
    return value ? *value : -1;
}

CWaterPriceMeasurementData Message()
{
    CKey key;
    key.MakeNewKey(true);
    CWaterPriceMeasurementData data;
    data.currency_code = "USD";
    data.price = 1'690'000;
    data.measurer = key.GetPubKey();
    data.timestamp = 1'765'000'000;
    data.invite_id = uint256::ONE;
    data.proof_type = "url";
    data.proof_data = "https://example.org/water";
    data.signature = {0x01};
    return data;
}
} // namespace

// (The fixture only provides what making a key needs.)
BOOST_FIXTURE_TEST_SUITE(o_container_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(a_liter_is_a_liter)
{
    BOOST_CHECK_EQUAL(PerLiter(1'500'000, 1'000, L), 1'500'000);
    BOOST_CHECK_EQUAL(PerLiter(1'500'000, 1'000'000, ML), 1'500'000); // 1,000 mL
    BOOST_CHECK_EQUAL(PerLiter(1, 1'000, L), 1);
}

BOOST_AUTO_TEST_CASE(a_metric_container_that_is_not_a_liter)
{
    BOOST_CHECK_EQUAL(PerLiter(950'000, 950, L), 1'000'000);        // 0.95 for 0.95 L
    BOOST_CHECK_EQUAL(PerLiter(1'425'000, 950'000, ML), 1'500'000);   // 1.425 for 950 mL
    BOOST_CHECK_EQUAL(PerLiter(1'650'000, 1'100, L), 1'500'000);      // 1.65 for 1.1 L
    BOOST_CHECK_EQUAL(PerLiter(1'000'000, 900, L), 1'111'111);        // rounded down
    BOOST_CHECK_EQUAL(PerLiter(1'000'000, 1'100, L), 909'090);        // rounded down
}

BOOST_AUTO_TEST_CASE(non_metric_containers)
{
    // 33.8 US fl oz = 0.9995852992125 L; 1.69 paid.
    BOOST_CHECK_EQUAL(PerLiter(1'690'000, 33'800, US_FLOZ), 1'690'701);
    // A US quart, 32 US fl oz and 2 US pints are the same 0.946352946 L; 1.42 paid.
    BOOST_CHECK_EQUAL(PerLiter(1'420'000, 1'000, US_QUART), 1'500'497);
    BOOST_CHECK_EQUAL(PerLiter(1'420'000, 32'000, US_FLOZ), 1'500'497);
    BOOST_CHECK_EQUAL(PerLiter(1'420'000, 2'000, US_PINT), 1'500'497);
    BOOST_CHECK_EQUAL(PerLiter(1'420'000, 250, US_GAL), 1'500'497);
    // 35.2 imperial fl oz = 1.0001398 L; 1.50 paid.
    BOOST_CHECK_EQUAL(PerLiter(1'500'000, 35'200, UK_FLOZ), 1'499'790);
    // The two fluid ounces are not the same size: the same label, the same price, two prices per liter.
    BOOST_CHECK(PerLiter(1'500'000, 34'000, US_FLOZ) != PerLiter(1'500'000, 34'000, UK_FLOZ));
    BOOST_CHECK_EQUAL(PerLiter(1'500'000, 34'000, US_FLOZ), 1'491'795);
    BOOST_CHECK_EQUAL(PerLiter(1'500'000, 34'000, UK_FLOZ), 1'552'724);
    // An imperial gallon is 4.54609 L exactly.
    BOOST_CHECK_EQUAL(PerLiter(4'546'090, 1'000, UK_GAL), 1'000'000);
    BOOST_CHECK_EQUAL(PerLiter(1'136'522, 1'000, UK_QUART), 999'999); // 1.1365225 L
    BOOST_CHECK_EQUAL(PerLiter(568'261, 1'000, UK_PINT), 999'999);    // 0.56826125 L
}

BOOST_AUTO_TEST_CASE(one_container_of_about_a_liter)
{
    // 0.9 L to 1.1 L, both included.
    BOOST_CHECK(!IsContainerAccepted(899, L));
    BOOST_CHECK(IsContainerAccepted(900, L));
    BOOST_CHECK(IsContainerAccepted(1'000, L));
    BOOST_CHECK(IsContainerAccepted(1'100, L));
    BOOST_CHECK(!IsContainerAccepted(1'101, L));
    BOOST_CHECK(!IsContainerAccepted(899'999, ML));
    BOOST_CHECK(IsContainerAccepted(900'000, ML));
    BOOST_CHECK(IsContainerAccepted(1'100'000, ML));
    BOOST_CHECK(!IsContainerAccepted(1'100'001, ML));
    // The usual bottles.
    BOOST_CHECK(!IsContainerAccepted(500, L));
    BOOST_CHECK(!IsContainerAccepted(1'500, L));
    BOOST_CHECK(IsContainerAccepted(33'800, US_FLOZ)); // 0.9996 L
    BOOST_CHECK(IsContainerAccepted(32'000, US_FLOZ)); // 0.9464 L
    BOOST_CHECK(IsContainerAccepted(1'000, US_QUART));
    BOOST_CHECK(IsContainerAccepted(2'000, US_PINT));
    BOOST_CHECK(IsContainerAccepted(35'200, UK_FLOZ)); // 1.0001 L
    BOOST_CHECK(!IsContainerAccepted(30'000, US_FLOZ)); // 0.8872 L
    BOOST_CHECK(!IsContainerAccepted(30'400, US_FLOZ)); // 0.8990 L
    BOOST_CHECK(IsContainerAccepted(30'500, US_FLOZ));  // 0.9020 L
    BOOST_CHECK(IsContainerAccepted(37'000, US_FLOZ));  // 1.0942 L
    BOOST_CHECK(!IsContainerAccepted(37'200, US_FLOZ)); // 1.1001 L
    BOOST_CHECK(!IsContainerAccepted(1'000, US_PINT));  // 0.473 L
    BOOST_CHECK(!IsContainerAccepted(1'000, UK_PINT));  // 0.568 L
    BOOST_CHECK(!IsContainerAccepted(2'000, UK_PINT));  // 1.137 L
    BOOST_CHECK(!IsContainerAccepted(1'000, UK_QUART)); // 1.137 L
    BOOST_CHECK(!IsContainerAccepted(1'000, US_GAL));
    BOOST_CHECK(!IsContainerAccepted(1'000, UK_GAL));
    // Nothing, less than nothing, not a unit, beyond the bound.
    BOOST_CHECK(!IsContainerAccepted(0, L));
    BOOST_CHECK(!IsContainerAccepted(-1'000, L));
    BOOST_CHECK(!IsContainerAccepted(1'000, 10));
    BOOST_CHECK(!IsContainerAccepted(1'000, 255));
    BOOST_CHECK(!IsContainerAccepted(MAX_CONTAINER_QUANTITY + 1, ML));
}

// The size in millionths of a liter, as the record of a measurement keeps it.
BOOST_AUTO_TEST_CASE(the_container_in_liters)
{
    const auto microliters{[](int64_t quantity, uint8_t unit) { return ContainerMicroliters(quantity, unit).value_or(-1); }};
    BOOST_CHECK_EQUAL(microliters(1'000, L), 1'000'000);
    BOOST_CHECK_EQUAL(microliters(950, L), 950'000);
    BOOST_CHECK_EQUAL(microliters(950'000, ML), 950'000);
    BOOST_CHECK_EQUAL(microliters(33'800, US_FLOZ), 999'585);   // 0.9995852992125 L
    BOOST_CHECK_EQUAL(microliters(32'000, US_FLOZ), 946'352);   // 0.946352946 L
    BOOST_CHECK_EQUAL(microliters(1'000, US_QUART), 946'352);
    BOOST_CHECK_EQUAL(microliters(35'200, UK_FLOZ), 1'000'139); // 1.0001398 L
    BOOST_CHECK_EQUAL(microliters(1'000, UK_PINT), 568'261);
    BOOST_CHECK_EQUAL(microliters(1'000, US_GAL), 3'785'411);
    // The largest quantity a message may carry, in the largest unit: no overflow.
    BOOST_CHECK_EQUAL(microliters(MAX_CONTAINER_QUANTITY, US_GAL), 37'854'117'840);
    BOOST_CHECK(!ContainerMicroliters(0, L));
    BOOST_CHECK(!ContainerMicroliters(-1, L));
    BOOST_CHECK(!ContainerMicroliters(1'000, 10));
    BOOST_CHECK(!ContainerMicroliters(MAX_CONTAINER_QUANTITY + 1, L));
}

BOOST_AUTO_TEST_CASE(what_gives_no_price)
{
    BOOST_CHECK(!PricePerLiter(0, 1'000, L));
    BOOST_CHECK(!PricePerLiter(-5, 1'000, L));
    BOOST_CHECK(!PricePerLiter(1'500'000, 0, L));
    BOOST_CHECK(!PricePerLiter(1'500'000, -1, L));
    BOOST_CHECK(!PricePerLiter(1'500'000, 1'000, 10));
    BOOST_CHECK(!PricePerLiter(1'500'000, MAX_CONTAINER_QUANTITY + 1, L));
    BOOST_CHECK(!PricePerLiter(1, 2'000, L)); // half a millionth: rounds down to nothing
    // The largest price a message carries, in the smallest container accepted: no overflow.
    BOOST_CHECK_EQUAL(PerLiter(CWaterPriceMeasurementData::MAX_PRICE, 900, L), 1'111'111'111'111'111);
    BOOST_CHECK_EQUAL(PerLiter(CWaterPriceMeasurementData::MAX_PRICE, 30'500, US_FLOZ), 1'108'656'482'027'639);
    // A price too large for a 64-bit amount once brought to a liter.
    BOOST_CHECK(!PricePerLiter(INT64_MAX, 1, ML));
}

BOOST_AUTO_TEST_CASE(units_are_named_and_read_back)
{
    for (uint8_t unit = 0; unit < 10; ++unit) {
        const auto info{GetContainerUnit(unit)};
        BOOST_REQUIRE(info.has_value());
        const auto read{ParseContainerUnit(info->name)};
        BOOST_REQUIRE_MESSAGE(read.has_value(), info->name);
        BOOST_CHECK_EQUAL(*read, unit);
    }
    BOOST_CHECK(!GetContainerUnit(10).has_value());
    BOOST_CHECK_EQUAL(ContainerUnitName(10), "unknown");
    BOOST_CHECK(ParseContainerUnit("l") == L);
    BOOST_CHECK(ParseContainerUnit("Litre") == L);
    BOOST_CHECK(ParseContainerUnit("ML") == ML);
    BOOST_CHECK(ParseContainerUnit("us_floz") == US_FLOZ);
    BOOST_CHECK(ParseContainerUnit("US fl. oz.") == US_FLOZ);
    BOOST_CHECK(ParseContainerUnit("imp fl oz") == UK_FLOZ);
    BOOST_CHECK(ParseContainerUnit("Imperial pint") == UK_PINT);
    BOOST_CHECK(ParseContainerUnit("us qt") == US_QUART);
    // Without its system a fluid ounce, a pint, a quart or a gallon is not read.
    for (const char* ambiguous : {"fl oz", "floz", "oz", "pint", "quart", "gal", "gallon", "", "cup", "kg"}) {
        BOOST_CHECK_MESSAGE(!ParseContainerUnit(ambiguous).has_value(), ambiguous);
    }
}

BOOST_AUTO_TEST_CASE(the_message_carries_its_container)
{
    // Without a word on the container: one liter.
    CWaterPriceMeasurementData plain{Message()};
    BOOST_CHECK(plain.IsValid());
    BOOST_CHECK_EQUAL(plain.container_quantity, 1'000);
    BOOST_CHECK_EQUAL(plain.container_unit, L);
    BOOST_CHECK(plain.PricePerLiter() == 1'690'000);

    CWaterPriceMeasurementData bottle{plain};
    bottle.container_quantity = 33'800;
    bottle.container_unit = US_FLOZ;
    BOOST_CHECK(bottle.IsValid());
    BOOST_CHECK(bottle.PricePerLiter() == 1'690'701);
    // The container is part of what the measurer signs.
    BOOST_CHECK(bottle.GetHash() != plain.GetHash());
    CWaterPriceMeasurementData other_unit{bottle};
    other_unit.container_unit = UK_FLOZ;
    BOOST_CHECK(other_unit.GetHash() != bottle.GetHash());

    // Written and read back.
    CWaterPriceMeasurementData read;
    BOOST_REQUIRE(CWaterPriceMeasurementData::FromScript(bottle.ToScript(), read));
    BOOST_CHECK_EQUAL(read.container_quantity, 33'800);
    BOOST_CHECK_EQUAL(read.container_unit, US_FLOZ);
    BOOST_CHECK_EQUAL(read.price, bottle.price);
    BOOST_CHECK(read.GetHash() == bottle.GetHash());
    BOOST_CHECK(read.IsValid());

    // Not one container of about a liter, or not a unit: the message is not valid.
    for (const auto& [quantity, unit] : {std::pair<int64_t, uint8_t>{500, L}, {1'500, L}, {1'000, US_GAL}, {1'000, UK_QUART}, {0, L}, {-1'000, L}, {1'000, uint8_t{10}}}) {
        CWaterPriceMeasurementData bad{plain};
        bad.container_quantity = quantity;
        bad.container_unit = unit;
        BOOST_CHECK_MESSAGE(!bad.IsValid(), std::to_string(quantity) + " of unit " + std::to_string(unit));
    }
}

BOOST_AUTO_TEST_SUITE_END()
