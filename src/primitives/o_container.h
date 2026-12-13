// Copyright (c) 2026 The O Blockchain Developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_PRIMITIVES_O_CONTAINER_H
#define BITCOIN_PRIMITIVES_O_CONTAINER_H

#include <arith_uint256.h>

#include <cstdint>
#include <optional>
#include <string>

/**
 * The container of a water price measurement.
 *
 * 1 O is the price of one liter of potable water. Water is sold in containers
 * that are close to a liter and rarely exactly one, and not everywhere in
 * metric sizes (a US quart, 33.8 US fluid ounces, 35.2 imperial fluid ounces).
 * A measurement therefore says what was paid AND for what container, and every
 * node works out the same price per liter from the two.
 *
 * Whole numbers only: the result is part of what every node must agree on.
 *  - a quantity is in thousandths of its unit (33.8 fl oz = 33,800);
 *  - a unit is an exact fraction of a liter, from its legal definition:
 *    the US gallon is 231 cubic inches = 3.785411784 L, the imperial gallon is
 *    4.54609 L; the fluid ounce is 1/128 of the first and 1/160 of the second.
 *
 * The US and the imperial fluid ounce, pint, quart and gallon are different
 * sizes (the US pint is 0.473 L, the imperial pint 0.568 L). They are separate
 * units here and neither is a default.
 */
namespace OTransactions {

enum class ContainerUnit : uint8_t {
    LITER = 0,
    MILLILITER = 1,
    US_FLUID_OUNCE = 2,
    UK_FLUID_OUNCE = 3,
    US_PINT = 4,
    UK_PINT = 5,
    US_QUART = 6,
    UK_QUART = 7,
    US_GALLON = 8,
    UK_GALLON = 9,
};

/** A quantity is carried in thousandths of its unit. */
inline constexpr int64_t CONTAINER_QUANTITY_UNITS{1000};
/** Largest quantity a message may carry: 10,000 units. It only bounds the arithmetic. */
inline constexpr int64_t MAX_CONTAINER_QUANTITY{10'000 * CONTAINER_QUANTITY_UNITS};

/** The container measured is one container of about a liter: from 0.9 L to
 *  1.1 L, both included. (The tolerance of the design, kept; a parameter of
 *  the measurement rules, not of the arithmetic below.) */
inline constexpr int64_t CONTAINER_MIN_MILLILITERS{900};
inline constexpr int64_t CONTAINER_MAX_MILLILITERS{1100};

struct ContainerUnitInfo {
    int64_t liters_num; //!< one unit is liters_num / liters_den liters, exactly
    int64_t liters_den;
    const char* name;
};

/** The size and the name of a unit; nothing for a value that is not a unit. */
inline std::optional<ContainerUnitInfo> GetContainerUnit(uint8_t unit)
{
    switch (static_cast<ContainerUnit>(unit)) {
    case ContainerUnit::LITER:          return ContainerUnitInfo{1, 1, "L"};
    case ContainerUnit::MILLILITER:     return ContainerUnitInfo{1, 1'000, "mL"};
    case ContainerUnit::US_FLUID_OUNCE: return ContainerUnitInfo{473'176'473, 16'000'000'000, "US fl oz"};
    case ContainerUnit::UK_FLUID_OUNCE: return ContainerUnitInfo{454'609, 16'000'000, "UK fl oz"};
    case ContainerUnit::US_PINT:        return ContainerUnitInfo{473'176'473, 1'000'000'000, "US pint"};
    case ContainerUnit::UK_PINT:        return ContainerUnitInfo{454'609, 800'000, "UK pint"};
    case ContainerUnit::US_QUART:       return ContainerUnitInfo{473'176'473, 500'000'000, "US quart"};
    case ContainerUnit::UK_QUART:       return ContainerUnitInfo{454'609, 400'000, "UK quart"};
    case ContainerUnit::US_GALLON:      return ContainerUnitInfo{473'176'473, 125'000'000, "US gal"};
    case ContainerUnit::UK_GALLON:      return ContainerUnitInfo{454'609, 100'000, "UK gal"};
    }
    return std::nullopt;
}

inline std::string ContainerUnitName(uint8_t unit)
{
    const auto info{GetContainerUnit(unit)};
    return info ? info->name : "unknown";
}

/** Read a unit as a person writes it: case, spaces, dots and underscores do
 *  not count ("US fl oz", "us_floz", "mL", "litre"). "imp" and "imperial" are
 *  read as "UK". A fluid ounce, pint, quart or gallon without its system is
 *  not read: the two differ by 4% to 20%. */
inline std::optional<uint8_t> ParseContainerUnit(const std::string& text)
{
    std::string key;
    for (const char c : text) {
        if (c == ' ' || c == '.' || c == '_' || c == '-') continue;
        key += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    for (const char* prefix : {"imperial", "imp"}) {
        const std::string p{prefix};
        if (key.compare(0, p.size(), p) == 0) { key = "uk" + key.substr(p.size()); break; }
    }
    const auto is{[&](std::initializer_list<const char*> names) {
        for (const char* name : names) if (key == name) return true;
        return false;
    }};
    if (is({"l", "liter", "liters", "litre", "litres"})) return static_cast<uint8_t>(ContainerUnit::LITER);
    if (is({"ml", "milliliter", "milliliters", "millilitre", "millilitres"})) return static_cast<uint8_t>(ContainerUnit::MILLILITER);
    if (is({"usfloz", "usfluidounce", "usfluidounces"})) return static_cast<uint8_t>(ContainerUnit::US_FLUID_OUNCE);
    if (is({"ukfloz", "ukfluidounce", "ukfluidounces"})) return static_cast<uint8_t>(ContainerUnit::UK_FLUID_OUNCE);
    if (is({"uspint", "uspints", "uspt"})) return static_cast<uint8_t>(ContainerUnit::US_PINT);
    if (is({"ukpint", "ukpints", "ukpt"})) return static_cast<uint8_t>(ContainerUnit::UK_PINT);
    if (is({"usquart", "usquarts", "usqt"})) return static_cast<uint8_t>(ContainerUnit::US_QUART);
    if (is({"ukquart", "ukquarts", "ukqt"})) return static_cast<uint8_t>(ContainerUnit::UK_QUART);
    if (is({"usgal", "usgallon", "usgallons"})) return static_cast<uint8_t>(ContainerUnit::US_GALLON);
    if (is({"ukgal", "ukgallon", "ukgallons"})) return static_cast<uint8_t>(ContainerUnit::UK_GALLON);
    return std::nullopt;
}

/** Is this one container of about a liter (CONTAINER_MIN_MILLILITERS to
 *  CONTAINER_MAX_MILLILITERS, both included)? */
inline bool IsContainerAccepted(int64_t quantity, uint8_t unit)
{
    const auto info{GetContainerUnit(unit)};
    if (!info || quantity <= 0 || quantity > MAX_CONTAINER_QUANTITY) return false;
    // milliliters = quantity / 1000 * num / den * 1000 = quantity * num / den.
    // quantity * num is under 10^7 * 2^29: far inside a 64-bit number.
    const int64_t scaled{quantity * info->liters_num};
    return scaled >= CONTAINER_MIN_MILLILITERS * info->liters_den && scaled <= CONTAINER_MAX_MILLILITERS * info->liters_den;
}

/** The size of the container in millionths of a liter (microliters), rounded
 *  down: 33.8 US fl oz is 999,585. For the record of a measurement; the price
 *  per liter below is worked out from the quantity and the unit, not from this
 *  rounded figure. */
inline std::optional<int64_t> ContainerMicroliters(int64_t quantity, uint8_t unit)
{
    const auto info{GetContainerUnit(unit)};
    if (!info || quantity <= 0 || quantity > MAX_CONTAINER_QUANTITY) return std::nullopt;
    // quantity / 1000 units, times num / den liters, times 10^6. At most
    // 10^7 * 473,176,473 * 1000 = 4.7 * 10^18: inside a 64-bit number.
    return quantity * info->liters_num * 1000 / info->liters_den;
}

/** The price of one liter, from the price paid for the container, in the unit
 *  of the price given (millionths of the fiat unit in a measurement):
 *
 *      price * 1000 * den / (quantity * num),   rounded down.
 *
 *  Any size the unit and the bound on the quantity allow: whether the
 *  container is ACCEPTED is IsContainerAccepted. Nothing when the price or the
 *  quantity is not positive, the unit is not one, or the result is zero or
 *  does not fit a 64-bit amount. */
inline std::optional<int64_t> PricePerLiter(int64_t price, int64_t quantity, uint8_t unit)
{
    const auto info{GetContainerUnit(unit)};
    if (!info || price <= 0 || quantity <= 0 || quantity > MAX_CONTAINER_QUANTITY) return std::nullopt;
    // The product passes 64 bits (10^15 * 1000 * 1.6 * 10^10): 256-bit arithmetic, exact.
    const arith_uint256 numerator{arith_uint256{static_cast<uint64_t>(price)} * arith_uint256{static_cast<uint64_t>(CONTAINER_QUANTITY_UNITS)} * arith_uint256{static_cast<uint64_t>(info->liters_den)}};
    const arith_uint256 divisor{arith_uint256{static_cast<uint64_t>(quantity)} * arith_uint256{static_cast<uint64_t>(info->liters_num)}};
    const arith_uint256 per_liter{numerator / divisor};
    if (per_liter == arith_uint256{0} || per_liter.bits() > 63) return std::nullopt;
    return static_cast<int64_t>(per_liter.GetLow64());
}

} // namespace OTransactions

#endif // BITCOIN_PRIMITIVES_O_CONTAINER_H
