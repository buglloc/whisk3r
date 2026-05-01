#pragma once

#include <mutex>

#include <esp_err.h>

#include <whisk/led_strip.h>
#include <whisk/ykled_sensor.h>

namespace WHISK {

class LedEffectController
{
public:
  explicit LedEffectController(LedStrip &led_strip);
  ~LedEffectController() = default;

  esp_err_t Initialize();
  void OnYkLedChanged(const YkLedEventData &data);
  void OnTouchChanged(bool active);
  void OnInFireChanged(bool active);

private:
  void ApplyLocked();

  LedStrip &led_strip_;
  std::mutex mutex_;
  LedEffect current_effect_{LedEffect::kIdle};
  bool initialized_{false};
  bool effect_applied_{false};
  bool yk_led_active_{false};
  bool touch_animation_active_{false};
  bool in_fire_active_{false};
  bool in_fire_signal_prev_{false};
};

} // namespace WHISK
