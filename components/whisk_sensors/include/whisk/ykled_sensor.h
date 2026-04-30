#pragma once

#include <atomic>
#include <cstdint>

#include <driver/gpio.h>
#include <esp_adc/adc_continuous.h>
#include <esp_err.h>
#include <esp_event.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace WHISK {

ESP_EVENT_DECLARE_BASE(WHISK_YKLED_EVENT);

enum class YkLedEvent : int32_t
{
  kLedOff = 0,
  kLedOn = 1,
};

const char *YkLedEventName(YkLedEvent event);

struct YkLedEventData
{
  int raw;
  bool led_on;
};

struct YkLedConfig
{
  gpio_num_t gpio;
  int led_on_threshold;
  int led_off_threshold;
  uint32_t sample_rate_hz;
  uint32_t read_buffer_samples;
};

class YkLedSensor
{
public:
  explicit YkLedSensor(const YkLedConfig &config);
  ~YkLedSensor();

  esp_err_t Initialize();
  esp_err_t Start();
  void Stop();

  gpio_num_t gpio() const;

private:
  enum class SampleState : uint8_t
  {
    kUnknown,
    kLedOff,
    kLedOn,
  };

  static void WorkerTask(void *arg);
  static bool OnAdcConversionDone(adc_continuous_handle_t handle, const adc_continuous_evt_data_t *event_data,
                                  void *user_data);
  static bool OnAdcPoolOverflow(adc_continuous_handle_t handle, const adc_continuous_evt_data_t *event_data,
                                void *user_data);

  esp_err_t InitializeAdc();
  esp_err_t StartWorker();
  void StopWorker();
  void ReadAvailableSamples();
  void ProcessSamples(const uint8_t *data, uint32_t size);
  void RecordRawSample(int raw);
  SampleState ClassifyRawSample(int raw) const;
  void PublishIfStateChanged(SampleState sample_state, int raw);
  esp_err_t PublishState(bool led_on, int raw) const;

  YkLedConfig config_;
  adc_continuous_handle_t adc_handle_{nullptr};
  adc_unit_t adc_unit_{ADC_UNIT_1};
  adc_channel_t adc_channel_{ADC_CHANNEL_0};
  uint8_t *read_buffer_{nullptr};
  uint32_t read_buffer_bytes_{0};
  std::atomic_uint adc_pool_overflows_{0};
  SemaphoreHandle_t worker_done_{nullptr};
  TaskHandle_t worker_task_{nullptr};
  bool initialized_{false};
  std::atomic_bool running_{false};
  std::atomic_bool adc_started_{false};
  std::atomic_bool worker_stop_requested_{false};
  bool state_initialized_{false};
  bool led_on_{false};
  bool have_last_observed_sample_state_{false};
  SampleState last_observed_sample_state_{SampleState::kUnknown};
  bool have_last_raw_{false};
  int last_raw_{0};
};

} // namespace WHISK
