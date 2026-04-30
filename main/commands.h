#pragma once

#include <cstdint>

namespace WHISK {

constexpr uint16_t kVendorDefinedCommandUsageBase = 0xF000;
constexpr uint16_t kVendorDefinedCommandUsageLast = 0xF01F;

enum class BleCommandId : uint8_t
{
  YkTouch = 0,
  InFire = 1,
};

struct ParsedBleCommand
{
  BleCommandId id;
  uint16_t usage;
  bool active{true};
};

} // namespace WHISK
