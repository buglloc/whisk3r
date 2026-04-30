#pragma once

#include <cstdint>
#include <mutex>

#include <driver/gpio.h>
#include <esp_err.h>

namespace WHISK {

class YkTouch
{
public:
  explicit YkTouch(gpio_num_t gpio);
  ~YkTouch();

  esp_err_t Initialize();
  void SetActive(bool active);
  gpio_num_t gpio() const;

private:
  gpio_num_t gpio_;
  std::mutex mutex_;
  bool initialized_{false};
  bool active_{false};
};

} // namespace WHISK
