#include "command_dispatcher.h"

#include <esp_log.h>

namespace WHISK {

namespace {

constexpr char kTag[] = "whisk3r::command";

const char *CommandName(const BleCommandId id)
{
  switch (id) {
  case BleCommandId::YkTouch:
    return "yk_touch";
  case BleCommandId::InFire:
    return "in_fire";
  default:
    return "unknown";
  }
}

} // namespace

CommandDispatcher::CommandDispatcher(LedEffectController &led_effect_controller, YkTouch &yk_touch)
    : led_effect_controller_(led_effect_controller), yk_touch_(yk_touch)
{
}

void CommandDispatcher::Dispatch(const ParsedBleCommand &command)
{
  ESP_LOGI(kTag, "Dispatching BLE command %s (usage=0x%04X active=%s)", CommandName(command.id), command.usage,
           command.active ? "yes" : "no");

  switch (command.id) {
  case BleCommandId::InFire:
    led_effect_controller_.OnInFireChanged(command.active);
    break;
  case BleCommandId::YkTouch:
    led_effect_controller_.OnTouchChanged(command.active);
    yk_touch_.SetActive(command.active);
    break;
  default:
    ESP_LOGW(kTag, "No handler for BLE command %u", static_cast<uint8_t>(command.id));
    break;
  }
}

} // namespace WHISK
