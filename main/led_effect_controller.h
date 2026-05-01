#pragma once

#include <mutex>

#include <esp_err.h>

#include <whisk/led_strip.h>

namespace WHISK {

class LedEffectController
{
public:
  explicit LedEffectController(LedStrip &led_strip);
  ~LedEffectController() = default;

  esp_err_t Initialize();
  void OnYkLedChanged(const bool active);
  void OnTouchChanged(bool active);
  void OnInFireChanged(bool active);

private:
  void ApplyLocked();

  LedStrip &led_strip_;
  std::mutex mutex_;
  LedEffect current_effect_{LedEffect::kNone};
  bool initialized_{false};
  bool yk_led_active_{false};
  bool touch_active_{false};
  bool in_fire_active_{false};
  bool in_fire_signal_prev_{false};
};

} // namespace WHISK
