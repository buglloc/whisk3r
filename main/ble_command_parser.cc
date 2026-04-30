#include "ble_command_parser.h"

namespace WHISK {

std::optional<ParsedBleCommand> BleCommandParser::Parse(const esp_hid_usage_t usage, const uint8_t *data,
                                                        const std::size_t length)
{
  if (usage != ESP_HID_USAGE_CCONTROL || data == nullptr || length < 2) {
    return std::nullopt;
  }

  const uint16_t raw_usage = static_cast<uint16_t>(data[0]) | (static_cast<uint16_t>(data[1]) << 8U);
  if (raw_usage == 0U) {
    if (last_usage_.has_value() && last_usage_.value() >= kVendorDefinedCommandUsageBase &&
        last_usage_.value() <= kVendorDefinedCommandUsageLast) {
      const uint16_t released_usage = last_usage_.value();
      last_usage_.reset();
      return ParsedBleCommand{
          .id = static_cast<BleCommandId>(released_usage - kVendorDefinedCommandUsageBase),
          .usage = released_usage,
          .active = false,
      };
    }

    last_usage_.reset();
    return std::nullopt;
  }

  if (last_usage_.has_value() && last_usage_.value() == raw_usage) {
    return std::nullopt;
  }

  last_usage_ = raw_usage;
  if (raw_usage < kVendorDefinedCommandUsageBase || raw_usage > kVendorDefinedCommandUsageLast) {
    return std::nullopt;
  }

  return ParsedBleCommand{
      .id = static_cast<BleCommandId>(raw_usage - kVendorDefinedCommandUsageBase),
      .usage = raw_usage,
      .active = true,
  };
}

void BleCommandParser::Reset()
{
  last_usage_.reset();
}

} // namespace WHISK
