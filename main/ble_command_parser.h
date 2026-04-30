#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include <esp_hid_common.h>

#include "commands.h"

namespace WHISK {

class BleCommandParser
{
public:
  std::optional<ParsedBleCommand> Parse(esp_hid_usage_t usage, const uint8_t *data, std::size_t length);
  void Reset();

private:
  std::optional<uint16_t> last_usage_;
};

} // namespace WHISK
