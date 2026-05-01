#include "led_effect_controller.h"

#include <esp_log.h>

namespace WHISK {

namespace {

constexpr char kTag[] = "whisk3r::led_effect_ctl";

} // namespace

LedEffectController::LedEffectController(LedStrip &led_strip) : led_strip_(led_strip) {}

esp_err_t LedEffectController::Initialize()
{
  std::lock_guard<std::mutex> lock(mutex_);
  if (initialized_) {
    return ESP_OK;
  }

  initialized_ = true;
  ApplyLocked();
  return ESP_OK;
}

void LedEffectController::OnYkLedChanged(const YkLedEventData &data)
{
  std::lock_guard<std::mutex> lock(mutex_);
  if (!initialized_) {
    ESP_LOGW(kTag, "ignoring YubiKey LED event before initialization");
    return;
  }

  yk_led_active_ = data.led_on;
  ApplyLocked();
}

void LedEffectController::OnTouchChanged(const bool active)
{
  std::lock_guard<std::mutex> lock(mutex_);
  if (!initialized_) {
    ESP_LOGW(kTag, "ignoring touch command before initialization");
    return;
  }

  touch_animation_active_ = active;
  ApplyLocked();
}

void LedEffectController::OnInFireChanged(const bool active)
{
  std::lock_guard<std::mutex> lock(mutex_);
  if (!initialized_) {
    ESP_LOGW(kTag, "ignoring InFire command before initialization");
    return;
  }

#if CONFIG_WHISK_FIRE_MODE_TOGGLE
  const bool rising_edge = active && !in_fire_signal_prev_;
  in_fire_signal_prev_ = active;
  if (rising_edge) {
    in_fire_active_ = !in_fire_active_;
  } else {
    return;
  }
#else
  in_fire_active_ = active;
#endif

  ApplyLocked();
}

void LedEffectController::ApplyLocked()
{
  if (!initialized_) {
    return;
  }

  LedEffect next_effect = LedEffect::kIdle;
  if (in_fire_active_) {
    next_effect = LedEffect::kFire;
  } else if (touch_animation_active_) {
    next_effect = LedEffect::kColorPulse;
  } else if (yk_led_active_) {
    next_effect = LedEffect::kSplitTone;
  }
  if (effect_applied_ && next_effect == current_effect_) {
    return;
  }

  const esp_err_t err = led_strip_.Play(next_effect);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "failed to play LED effect: %s", esp_err_to_name(err));
    return;
  }

  current_effect_ = next_effect;
  effect_applied_ = true;
}

} // namespace WHISK
