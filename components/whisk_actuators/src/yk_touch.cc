#include "whisk/yk_touch.h"

#include <esp_check.h>
#include <esp_err.h>
#include <esp_log.h>

namespace WHISK {

namespace {

constexpr char kTag[] = "whisk3r::yk_touch";

} // namespace

YkTouch::YkTouch(const gpio_num_t gpio) : gpio_(gpio) {}

esp_err_t YkTouch::Initialize()
{
  if (gpio_ < 0 || gpio_ >= GPIO_NUM_MAX) {
    ESP_LOGE(kTag, "invalid GPIO: %d", static_cast<int>(gpio_));
    return ESP_ERR_INVALID_ARG;
  }

  gpio_config_t io_config{};
  io_config.pin_bit_mask = (1ULL << static_cast<unsigned>(gpio_));
  io_config.mode = GPIO_MODE_OUTPUT;
  io_config.pull_up_en = GPIO_PULLUP_DISABLE;
  io_config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  io_config.intr_type = GPIO_INTR_DISABLE;

  esp_err_t err;
  err = gpio_config(&io_config);
  ESP_RETURN_ON_ERROR(err, kTag, "gpio_config failed");
  err = gpio_set_level(gpio_, 0);
  ESP_RETURN_ON_ERROR(err, kTag, "gpio_set_level failed");

  initialized_ = true;
  ESP_LOGI(kTag, "initialized on GPIO %d", static_cast<int>(gpio_));
  return ESP_OK;
}

YkTouch::~YkTouch()
{
  std::lock_guard<std::mutex> lock(mutex_);

  if (initialized_) {
    const esp_err_t err = gpio_set_level(gpio_, 0);
    if (err != ESP_OK) {
      ESP_LOGE(kTag, "failed to set GPIO %d low: %s", static_cast<int>(gpio_), esp_err_to_name(err));
    }
  }
}

void YkTouch::SetActive(const bool active)
{
  std::lock_guard<std::mutex> lock(mutex_);

  if (!initialized_) {
    ESP_LOGE(kTag, "ignoring command before initialization");
    return;
  }

  if (active_ == active) {
    return;
  }

  const esp_err_t err = gpio_set_level(gpio_, active ? 1 : 0);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "failed to set GPIO %d %s: %s", static_cast<int>(gpio_), active ? "HIGH" : "LOW",
             esp_err_to_name(err));
    return;
  }

  active_ = active;
  ESP_LOGI(kTag, "GPIO %d -> %s", static_cast<int>(gpio_), active ? "HIGH" : "LOW");
}

gpio_num_t YkTouch::gpio() const
{
  return gpio_;
}

} // namespace WHISK
