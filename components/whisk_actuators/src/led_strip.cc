#include "whisk/led_strip.h"

#include <algorithm>
#include <array>
#include <cinttypes>

#include <esp_check.h>
#include <esp_log.h>

namespace WHISK {

namespace {

constexpr char kTag[] = "whisk3r::led_strip";

constexpr size_t kLeftLedCount = 4;
constexpr size_t kTopLedCount = 3;
constexpr size_t kRightLedCount = 5;
constexpr size_t kTailLedCount = 2;
constexpr size_t kCatLedCount = kLeftLedCount + kTopLedCount + kRightLedCount + kTailLedCount;

constexpr uint32_t kWs2812ResolutionHz = 10'000'000;
constexpr uint32_t kFrameIntervalMs = 40;
constexpr uint32_t kWorkerStackBytes = 3072;
constexpr UBaseType_t kWorkerPriority = tskIDLE_PRIORITY + 2;

constexpr LedStrip::Rgb kBlue{0, 42, 255};
constexpr LedStrip::Rgb kPurple{170, 0, 255};
constexpr LedStrip::Rgb kCyberCyan{0, 220, 255};
constexpr LedStrip::Rgb kHotMagenta{255, 0, 150};
constexpr LedStrip::Rgb kFireRed{190, 18, 0};
constexpr LedStrip::Rgb kFireOrange{235, 72, 0};
constexpr LedStrip::Rgb kFireYellow{255, 175, 28};

enum class CatSection : uint8_t
{
  kLeft,
  kTop,
  kRight,
  kTail,
};

struct CatPixel
{
  size_t index;
  CatSection section;
  uint8_t position;
  uint8_t count;
  uint8_t perimeter_offset;
};

// Physical LED order: left(0-3), top(4-6), right(7-11), tail(12-13).
constexpr std::array<CatPixel, kCatLedCount> kCatPixels{{
    {0, CatSection::kLeft, 0, kLeftLedCount, 0},
    {1, CatSection::kLeft, 1, kLeftLedCount, 1},
    {2, CatSection::kLeft, 2, kLeftLedCount, 2},
    {3, CatSection::kLeft, 3, kLeftLedCount, 3},
    {4, CatSection::kTop, 0, kTopLedCount, 4},
    {5, CatSection::kTop, 1, kTopLedCount, 5},
    {6, CatSection::kTop, 2, kTopLedCount, 6},
    {7, CatSection::kRight, 0, kRightLedCount, 7},
    {8, CatSection::kRight, 1, kRightLedCount, 8},
    {9, CatSection::kRight, 2, kRightLedCount, 9},
    {10, CatSection::kRight, 3, kRightLedCount, 10},
    {11, CatSection::kRight, 4, kRightLedCount, 11},
    {12, CatSection::kTail, 0, kTailLedCount, 12},
    {13, CatSection::kTail, 1, kTailLedCount, 13},
}};

uint8_t TriangleWave(const uint32_t phase)
{
  const uint8_t wrapped = static_cast<uint8_t>(phase & 0xFFU);
  return wrapped < 128 ? static_cast<uint8_t>(wrapped * 2U) : static_cast<uint8_t>((255U - wrapped) * 2U);
}

uint8_t SectionProgress(const CatPixel &pixel)
{
  if (pixel.count <= 1) {
    return 0;
  }
  return static_cast<uint8_t>(static_cast<uint16_t>(pixel.position) * 255U / (pixel.count - 1U));
}

LedStrip::Rgb YkLedColor(const CatSection section)
{
  switch (section) {
  case CatSection::kLeft:
    return kBlue;
  case CatSection::kTop:
    return kCyberCyan;
  case CatSection::kRight:
    return kPurple;
  case CatSection::kTail:
    return kHotMagenta;
  }
  return kBlue;
}

} // namespace

LedStrip::LedStrip() = default;

LedStrip::LedStrip(const LedStripConfig &config) : config_(config)
{
  config_.brightness = std::min<uint8_t>(config_.brightness, 255);
}

LedStrip::~LedStrip()
{
  Stop();

  if (timer_ != nullptr) {
    esp_timer_delete(timer_);
  }

  StopWorker();

  if (strip_ != nullptr) {
    led_strip_del(strip_);
  }

  if (worker_done_ != nullptr) {
    vSemaphoreDelete(worker_done_);
  }

  if (mutex_ != nullptr) {
    vSemaphoreDelete(mutex_);
  }
}

esp_err_t LedStrip::Initialize()
{
  if (initialized_) {
    return ESP_OK;
  }

  if (!GPIO_IS_VALID_OUTPUT_GPIO(config_.gpio)) {
    ESP_LOGE(kTag, "invalid WS2812B GPIO: %d", static_cast<int>(config_.gpio));
    return ESP_ERR_INVALID_ARG;
  }

  mutex_ = xSemaphoreCreateMutex();
  if (mutex_ == nullptr) {
    ESP_LOGE(kTag, "xSemaphoreCreateMutex failed");
    return ESP_ERR_NO_MEM;
  }

  esp_err_t err;
  err = InitStrip();
  ESP_RETURN_ON_ERROR(err, kTag, "InitStrip failed");

  err = StartWorker();
  ESP_RETURN_ON_ERROR(err, kTag, "StartWorker failed");

  esp_timer_create_args_t timer_args{};
  timer_args.callback = &LedStrip::TimerCallback;
  timer_args.arg = this;
  timer_args.dispatch_method = ESP_TIMER_TASK;
  timer_args.name = "whisk_led";
  err = esp_timer_create(&timer_args, &timer_);
  ESP_RETURN_ON_ERROR(err, kTag, "esp_timer_create failed");

  initialized_ = true;
  Play(LedEffect::kIdle);
  ESP_LOGI(kTag, "cat perimeter strip initialized: gpio=%d brightness=%u", static_cast<int>(config_.gpio),
           config_.brightness);
  return ESP_OK;
}

esp_err_t LedStrip::Play(const LedEffect effect)
{
  if (!initialized_) {
    return ESP_ERR_INVALID_STATE;
  }

  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) != pdTRUE) {
    return ESP_ERR_TIMEOUT;
  }

  if (running_) {
    esp_timer_stop(timer_);
    running_ = false;
  }

  effect_ = effect;
  frame_ = 0;
  RenderFrame();
  const bool animated = IsAnimated(effect);
  const esp_err_t err = animated ? StartTicker(kFrameIntervalMs) : ESP_OK;

  xSemaphoreGive(mutex_);
  return err;
}

void LedStrip::Stop()
{
  if (!initialized_) {
    return;
  }

  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) != pdTRUE) {
    return;
  }

  if (running_) {
    esp_timer_stop(timer_);
    running_ = false;
  }

  ClearPixels();
  Flush();
  xSemaphoreGive(mutex_);
}

void LedStrip::TimerCallback(void *arg)
{
  auto *self = static_cast<LedStrip *>(arg);
  if (self == nullptr || self->mutex_ == nullptr) {
    return;
  }

  if (self->worker_task_ != nullptr) {
    xTaskNotifyGive(self->worker_task_);
  }
}

void LedStrip::WorkerTask(void *arg)
{
  auto *self = static_cast<LedStrip *>(arg);
  if (self == nullptr) {
    vTaskDelete(nullptr);
    return;
  }

  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

    if (self->worker_stop_requested_) {
      break;
    }

    if (xSemaphoreTake(self->mutex_, 0) != pdTRUE) {
      continue;
    }

    if (self->running_) {
      self->RenderFrame();
      ++self->frame_;
    }

    xSemaphoreGive(self->mutex_);
  }

  self->worker_task_ = nullptr;
  if (self->worker_done_ != nullptr) {
    xSemaphoreGive(self->worker_done_);
  }
  vTaskDelete(nullptr);
}

esp_err_t LedStrip::InitStrip()
{
  led_strip_config_t strip_config{};
  strip_config.strip_gpio_num = config_.gpio;
  strip_config.max_leds = kCatLedCount;
  strip_config.led_model = LED_MODEL_WS2812;
  strip_config.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
  strip_config.flags.invert_out = false;

  led_strip_rmt_config_t rmt_config{};
  rmt_config.clk_src = RMT_CLK_SRC_DEFAULT;
  rmt_config.resolution_hz = kWs2812ResolutionHz;
  rmt_config.mem_block_symbols = 0;
  rmt_config.flags.with_dma = false;

  esp_err_t err;
  err = led_strip_new_rmt_device(&strip_config, &rmt_config, &strip_);
  ESP_RETURN_ON_ERROR(err, kTag, "led_strip_new_rmt_device failed");
  return ESP_OK;
}

esp_err_t LedStrip::StartWorker()
{
  worker_done_ = xSemaphoreCreateBinary();
  if (worker_done_ == nullptr) {
    ESP_LOGE(kTag, "xSemaphoreCreateBinary failed");
    return ESP_ERR_NO_MEM;
  }

  worker_stop_requested_ = false;
  const BaseType_t created =
      xTaskCreate(&LedStrip::WorkerTask, "whisk_led", kWorkerStackBytes, this, kWorkerPriority, &worker_task_);
  if (created != pdPASS) {
    ESP_LOGE(kTag, "xTaskCreate failed");
    return ESP_ERR_NO_MEM;
  }

  return ESP_OK;
}

void LedStrip::StopWorker()
{
  if (worker_task_ == nullptr) {
    return;
  }

  worker_stop_requested_ = true;
  xTaskNotifyGive(worker_task_);

  if (worker_done_ != nullptr) {
    xSemaphoreTake(worker_done_, pdMS_TO_TICKS(1000));
  }
}

esp_err_t LedStrip::StartTicker(const uint32_t interval_ms)
{
  esp_err_t err = esp_timer_start_periodic(timer_, interval_ms * 1000);
  ESP_RETURN_ON_ERROR(err, kTag, "esp_timer_start_periodic failed");
  running_ = true;
  return ESP_OK;
}

void LedStrip::RenderFrame()
{
  switch (effect_) {
  case LedEffect::kNone:
  case LedEffect::kIdle:
    RenderIdle();
    break;
  case LedEffect::kYkLed:
    RenderYkLed();
    break;
  case LedEffect::kTouch:
    RenderTouch();
    break;
  case LedEffect::kFire:
    RenderFire();
    break;
  }

  Flush();
}

void LedStrip::RenderIdle()
{
  ClearPixels();
}

void LedStrip::RenderYkLed()
{
  for (const CatPixel &pixel : kCatPixels) {
    SetPixel(pixel.index, YkLedColor(pixel.section));
  }
}

void LedStrip::RenderTouch()
{
  for (const CatPixel &pixel : kCatPixels) {
    const uint32_t offset = pixel.perimeter_offset * 256U / kCatLedCount;
    const uint8_t pulse = TriangleWave(frame_ * 15U + offset);
    const uint8_t flicker = TriangleWave(frame_ * 41U + pixel.position * 53U + offset / 2U);
    const Rgb base = YkLedColor(pixel.section);
    const Rgb accent = Blend(kCyberCyan, kHotMagenta, pulse);
    const Rgb color = Blend(base, accent, static_cast<uint8_t>(72U + pulse / 2U));
    const uint8_t level = static_cast<uint8_t>(88U + pulse / 3U + flicker / 10U);
    SetPixel(pixel.index, Scale(color, level));
  }
}

void LedStrip::RenderFire()
{
  for (const CatPixel &pixel : kCatPixels) {
    uint32_t phase = frame_ * 29U + pixel.position * 47U;
    uint8_t floor = 80;
    switch (pixel.section) {
    case CatSection::kLeft:
      phase += 17U;
      floor = 86;
      break;
    case CatSection::kTop:
      phase += 83U + SectionProgress(pixel) / 2U;
      floor = 64;
      break;
    case CatSection::kRight:
      phase += 139U + (pixel.count - 1U - pixel.position) * 19U;
      floor = 86;
      break;
    case CatSection::kTail:
      phase += 211U + pixel.position * 41U;
      floor = 104;
      break;
    }

    const uint8_t heat = TriangleWave(phase);
    const Rgb base = Blend(kFireRed, kFireOrange, heat);
    const uint8_t spark = heat > 172 ? static_cast<uint8_t>((heat - 172U) * 3U) : 0;
    const Rgb color = Blend(base, kFireYellow, spark);
    const uint8_t level = static_cast<uint8_t>(floor + heat / 3U);
    SetPixel(pixel.index, Scale(color, level));
  }
}

bool LedStrip::IsAnimated(const LedEffect effect) const
{
  switch (effect) {
  case LedEffect::kNone:
  case LedEffect::kIdle:
  case LedEffect::kYkLed:
    return false;
  case LedEffect::kTouch:
  case LedEffect::kFire:
    return true;
  }
  return false;
}

esp_err_t LedStrip::Flush()
{
  esp_err_t err;
  err = led_strip_refresh(strip_);
  ESP_RETURN_ON_ERROR(err, kTag, "led_strip_refresh failed");
  return ESP_OK;
}

void LedStrip::ClearPixels()
{
  for (size_t i = 0; i < kCatLedCount; ++i) {
    SetPixel(i, Rgb{0, 0, 0});
  }
}

void LedStrip::SetPixel(const size_t index, const Rgb color)
{
  if (index >= kCatLedCount) {
    return;
  }

  const Rgb scaled = Scale(color, config_.brightness);
  const esp_err_t err = led_strip_set_pixel(strip_, index, scaled.r, scaled.g, scaled.b);
  if (err != ESP_OK) {
    ESP_LOGW(kTag, "led_strip_set_pixel(%zu) failed: %s", index, esp_err_to_name(err));
  }
}

LedStrip::Rgb LedStrip::Scale(const Rgb color, const uint8_t brightness) const
{
  return Rgb{
      .r = static_cast<uint8_t>(static_cast<uint16_t>(color.r) * brightness / 255),
      .g = static_cast<uint8_t>(static_cast<uint16_t>(color.g) * brightness / 255),
      .b = static_cast<uint8_t>(static_cast<uint16_t>(color.b) * brightness / 255),
  };
}

LedStrip::Rgb LedStrip::Blend(const Rgb from, const Rgb to, const uint8_t amount) const
{
  const uint16_t keep = 255 - amount;
  return Rgb{
      .r = static_cast<uint8_t>((static_cast<uint16_t>(from.r) * keep + static_cast<uint16_t>(to.r) * amount) / 255),
      .g = static_cast<uint8_t>((static_cast<uint16_t>(from.g) * keep + static_cast<uint16_t>(to.g) * amount) / 255),
      .b = static_cast<uint8_t>((static_cast<uint16_t>(from.b) * keep + static_cast<uint16_t>(to.b) * amount) / 255),
  };
}

} // namespace WHISK
