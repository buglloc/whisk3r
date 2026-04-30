#pragma once

#include "commands.h"

#include <whisk/yk_touch.h>

#include "led_effect_controller.h"

namespace WHISK {

class CommandDispatcher
{
public:
  CommandDispatcher(LedEffectController &led_effect_controller, YkTouch &yk_touch);

  void Dispatch(const ParsedBleCommand &command);

private:
  LedEffectController &led_effect_controller_;
  YkTouch &yk_touch_;
};

} // namespace WHISK
