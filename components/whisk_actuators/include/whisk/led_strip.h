#pragma once

#include <cstddef>
#include <cstdint>

#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <led_strip.h>

namespace WHISK {

struct LedStripConfig
{
  gpio_num_t gpio{GPIO_NUM_NC};
  uint8_t brightness{0};
};

enum class LedEffect : uint8_t
{
  kIdle = 0,
  kSplitTone,
  kColorPulse,
  kFire,
};

class LedStrip
{
public:
  struct Rgb
  {
    uint8_t r;
    uint8_t g;
    uint8_t b;
  };

  LedStrip();
  explicit LedStrip(const LedStripConfig &config);
  ~LedStrip();

  esp_err_t Initialize();
  esp_err_t Play(LedEffect effect);
  void Stop();

private:
  static void TimerCallback(void *arg);
  static void WorkerTask(void *arg);

  esp_err_t InitStrip();
  esp_err_t StartWorker();
  void StopWorker();
  esp_err_t StartTicker(uint32_t interval_ms);
  void RenderFrame();
  void RenderIdle();
  void RenderSplitTone();
  void RenderColorPulse();
  void RenderFire();
  bool IsAnimated(LedEffect effect) const;
  esp_err_t Flush();
  void ClearPixels();
  void SetPixel(size_t index, Rgb color);
  Rgb Scale(Rgb color, uint8_t brightness) const;
  Rgb Blend(Rgb from, Rgb to, uint8_t amount) const;

  LedStripConfig config_;
  led_strip_handle_t strip_{nullptr};
  esp_timer_handle_t timer_{nullptr};
  SemaphoreHandle_t mutex_{nullptr};
  SemaphoreHandle_t worker_done_{nullptr};
  TaskHandle_t worker_task_{nullptr};
  LedEffect effect_{LedEffect::kIdle};
  bool initialized_{false};
  bool running_{false};
  bool worker_stop_requested_{false};
  uint32_t frame_{0};
};

} // namespace WHISK
