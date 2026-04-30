#include "whisk/ykled_sensor.h"
#include "esp_err.h"

#include <sdkconfig.h>

#include <cstdlib>
#include <inttypes.h>

#include <esp_attr.h>
#include <esp_check.h>
#include <esp_idf_version.h>
#include <esp_log.h>
#include <soc/soc_caps.h>

namespace WHISK {

ESP_EVENT_DEFINE_BASE(WHISK_YKLED_EVENT);

namespace {

constexpr char kTag[] = "whisk3r::ykled";
constexpr adc_atten_t kAdcAttenuation = ADC_ATTEN_DB_12;
constexpr uint32_t kAdcMaxBufferedFrames = 4;
constexpr uint32_t kWorkerStackBytes = 4096;
constexpr UBaseType_t kWorkerPriority = tskIDLE_PRIORITY + 2;

#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S2
constexpr adc_digi_output_format_t kAdcOutputFormat = ADC_DIGI_OUTPUT_FORMAT_TYPE1;
#else
constexpr adc_digi_output_format_t kAdcOutputFormat = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
#endif
#endif

adc_digi_convert_mode_t AdcConversionMode(const adc_unit_t unit)
{
  return unit == ADC_UNIT_1 ? ADC_CONV_SINGLE_UNIT_1 : ADC_CONV_SINGLE_UNIT_2;
}

uint32_t AdcSampleChannel(const adc_digi_output_data_t &sample)
{
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S2
  return sample.type1.channel;
#else
  return sample.type2.channel;
#endif
}

uint32_t AdcSampleUnit(const adc_digi_output_data_t &sample)
{
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S2
  (void)sample;
  return ADC_UNIT_1;
#else
  return sample.type2.unit;
#endif
}

uint32_t AdcSampleRaw(const adc_digi_output_data_t &sample)
{
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S2
  return sample.type1.data;
#else
  return sample.type2.data;
#endif
}

} // namespace

YkLedSensor::YkLedSensor(const YkLedConfig &config) : config_(config) {}

YkLedSensor::~YkLedSensor()
{
  Stop();
  StopWorker();

  if (adc_handle_ != nullptr) {
    adc_continuous_deinit(adc_handle_);
    adc_handle_ = nullptr;
  }

  std::free(read_buffer_);
  read_buffer_ = nullptr;

  if (worker_done_ != nullptr) {
    vSemaphoreDelete(worker_done_);
    worker_done_ = nullptr;
  }
}

esp_err_t YkLedSensor::Initialize()
{
  esp_err_t err;
  if (config_.gpio < 0 || config_.gpio >= GPIO_NUM_MAX) {
    ESP_LOGE(kTag, "Invalid YubiKey LED sensor GPIO: %d", static_cast<int>(config_.gpio));
    return ESP_ERR_INVALID_ARG;
  }

  if (config_.led_on_threshold <= config_.led_off_threshold) {
    ESP_LOGE(kTag, "Invalid YubiKey LED thresholds: on=%d must be greater than off=%d", config_.led_on_threshold,
             config_.led_off_threshold);
    return ESP_ERR_INVALID_ARG;
  }

  if (config_.sample_rate_hz < SOC_ADC_SAMPLE_FREQ_THRES_LOW ||
      config_.sample_rate_hz > SOC_ADC_SAMPLE_FREQ_THRES_HIGH) {
    ESP_LOGE(kTag, "Invalid YubiKey LED ADC sample rate: %" PRIu32 "Hz (supported: %d..%dHz)", config_.sample_rate_hz,
             SOC_ADC_SAMPLE_FREQ_THRES_LOW, SOC_ADC_SAMPLE_FREQ_THRES_HIGH);
    return ESP_ERR_INVALID_ARG;
  }

  if (config_.read_buffer_samples == 0) {
    ESP_LOGE(kTag, "Invalid YubiKey LED ADC read buffer: 0 samples");
    return ESP_ERR_INVALID_ARG;
  }

  err = InitializeAdc();
  ESP_RETURN_ON_ERROR(err, kTag, "InitializeAdc failed");

  err = StartWorker();
  ESP_RETURN_ON_ERROR(err, kTag, "StartWorker failed");

  adc_continuous_evt_cbs_t callbacks{};
  callbacks.on_conv_done = &YkLedSensor::OnAdcConversionDone;
  callbacks.on_pool_ovf = &YkLedSensor::OnAdcPoolOverflow;
  err = adc_continuous_register_event_callbacks(adc_handle_, &callbacks, this);
  ESP_RETURN_ON_ERROR(err, kTag, "adc_continuous_register_event_callbacks failed");

  initialized_ = true;
  ESP_LOGI(kTag, "YubiKey LED sensor initialized on GPIO %d at %" PRIu32 "Hz, %" PRIu32 " samples/frame",
           static_cast<int>(config_.gpio), config_.sample_rate_hz, config_.read_buffer_samples);
  return ESP_OK;
}

esp_err_t YkLedSensor::Start()
{
  if (!initialized_) {
    ESP_LOGE(kTag, "Ignoring YubiKey LED sensor start before initialization");
    return ESP_ERR_INVALID_STATE;
  }

  if (running_.load(std::memory_order_relaxed)) {
    return ESP_OK;
  }

  esp_err_t err = adc_continuous_flush_pool(adc_handle_);
  ESP_RETURN_ON_ERROR(err, kTag, "adc_continuous_flush_pool failed");

  err = adc_continuous_start(adc_handle_);
  ESP_RETURN_ON_ERROR(err, kTag, "adc_continuous_start failed");

  adc_pool_overflows_.store(0, std::memory_order_relaxed);
  adc_started_.store(true, std::memory_order_relaxed);
  running_.store(true, std::memory_order_relaxed);

  if (worker_task_ != nullptr) {
    xTaskNotifyGive(worker_task_);
  }

  ESP_LOGI(kTag, "YubiKey LED sensor continuous sampling started");
  return ESP_OK;
}

void YkLedSensor::Stop()
{
  const bool was_running = running_.exchange(false, std::memory_order_relaxed);
  const bool was_started = adc_started_.exchange(false, std::memory_order_relaxed);
  if (was_started && adc_handle_ != nullptr) {
    const esp_err_t err = adc_continuous_stop(adc_handle_);
    if (err != ESP_OK) {
      ESP_LOGW(kTag, "adc_continuous_stop failed: %s", esp_err_to_name(err));
    }
  }

  if (worker_task_ != nullptr) {
    xTaskNotifyGive(worker_task_);
  }

  if (was_running) {
    ESP_LOGI(kTag, "YubiKey LED sensor continuous sampling stopped");
  }
}

const char *YkLedEventName(const YkLedEvent event)
{
  switch (event) {
  case YkLedEvent::kLedOn:
    return "on";
  case YkLedEvent::kLedOff:
    return "off";
  }
  return "unknown";
}

gpio_num_t YkLedSensor::gpio() const
{
  return config_.gpio;
}

bool IRAM_ATTR YkLedSensor::OnAdcConversionDone(adc_continuous_handle_t, const adc_continuous_evt_data_t *,
                                                void *user_data)
{
  auto *self = static_cast<YkLedSensor *>(user_data);
  if (self == nullptr || self->worker_task_ == nullptr) {
    return false;
  }

  BaseType_t must_yield = pdFALSE;
  vTaskNotifyGiveFromISR(self->worker_task_, &must_yield);
  return must_yield == pdTRUE;
}

bool IRAM_ATTR YkLedSensor::OnAdcPoolOverflow(adc_continuous_handle_t, const adc_continuous_evt_data_t *,
                                              void *user_data)
{
  auto *self = static_cast<YkLedSensor *>(user_data);
  if (self == nullptr || self->worker_task_ == nullptr) {
    return false;
  }

  self->adc_pool_overflows_.fetch_add(1, std::memory_order_relaxed);
  BaseType_t must_yield = pdFALSE;
  vTaskNotifyGiveFromISR(self->worker_task_, &must_yield);
  return must_yield == pdTRUE;
}

void YkLedSensor::WorkerTask(void *arg)
{
  auto *self = static_cast<YkLedSensor *>(arg);
  if (self == nullptr) {
    vTaskDelete(nullptr);
    return;
  }

  while (!self->worker_stop_requested_.load(std::memory_order_relaxed)) {
    if (!self->running_.load(std::memory_order_relaxed)) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }

    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
    self->ReadAvailableSamples();
  }

  self->worker_task_ = nullptr;
  if (self->worker_done_ != nullptr) {
    xSemaphoreGive(self->worker_done_);
  }
  vTaskDelete(nullptr);
}

esp_err_t YkLedSensor::InitializeAdc()
{
  esp_err_t err = adc_continuous_io_to_channel(static_cast<int>(config_.gpio), &adc_unit_, &adc_channel_);
  ESP_RETURN_ON_ERROR(err, kTag, "GPIO %d is not ADC-capable", static_cast<int>(config_.gpio));

  read_buffer_bytes_ = config_.read_buffer_samples * SOC_ADC_DIGI_RESULT_BYTES;
  read_buffer_ = static_cast<uint8_t *>(std::malloc(read_buffer_bytes_));
  if (read_buffer_ == nullptr) {
    ESP_LOGE(kTag, "Failed to allocate %" PRIu32 " bytes for ADC read buffer", read_buffer_bytes_);
    return ESP_ERR_NO_MEM;
  }

  adc_continuous_handle_cfg_t handle_config{};
  handle_config.max_store_buf_size = read_buffer_bytes_ * kAdcMaxBufferedFrames;
  handle_config.conv_frame_size = read_buffer_bytes_;
  esp_err_t err_handle = adc_continuous_new_handle(&handle_config, &adc_handle_);
  ESP_RETURN_ON_ERROR(err_handle, kTag, "adc_continuous_new_handle failed");

  adc_digi_pattern_config_t pattern{};
  pattern.atten = kAdcAttenuation;
  pattern.channel = static_cast<uint8_t>(adc_channel_) & 0x7;
  pattern.unit = static_cast<uint8_t>(adc_unit_);
  pattern.bit_width = SOC_ADC_DIGI_MAX_BITWIDTH;

  adc_continuous_config_t adc_config{};
  adc_config.pattern_num = 1;
  adc_config.adc_pattern = &pattern;
  adc_config.sample_freq_hz = config_.sample_rate_hz;
  adc_config.conv_mode = AdcConversionMode(adc_unit_);
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
  adc_config.format = kAdcOutputFormat;
#endif
  err = adc_continuous_config(adc_handle_, &adc_config);
  ESP_RETURN_ON_ERROR(err, kTag, "adc_continuous_config failed");

  return ESP_OK;
}

esp_err_t YkLedSensor::StartWorker()
{
  worker_done_ = xSemaphoreCreateBinary();
  if (worker_done_ == nullptr) {
    ESP_LOGE(kTag, "xSemaphoreCreateBinary failed");
    return ESP_ERR_NO_MEM;
  }

  worker_stop_requested_.store(false, std::memory_order_relaxed);
  const BaseType_t created =
      xTaskCreate(&YkLedSensor::WorkerTask, "whisk_ykled", kWorkerStackBytes, this, kWorkerPriority, &worker_task_);
  if (created != pdPASS) {
    ESP_LOGE(kTag, "xTaskCreate failed");
    return ESP_ERR_NO_MEM;
  }

  return ESP_OK;
}

void YkLedSensor::StopWorker()
{
  if (worker_task_ == nullptr) {
    return;
  }

  worker_stop_requested_.store(true, std::memory_order_relaxed);
  xTaskNotifyGive(worker_task_);

  if (worker_done_ != nullptr) {
    xSemaphoreTake(worker_done_, pdMS_TO_TICKS(1000));
  }
}

void YkLedSensor::ReadAvailableSamples()
{
  const uint32_t overflow_count = adc_pool_overflows_.exchange(0, std::memory_order_relaxed);
  if (overflow_count > 0) {
    ESP_LOGW(kTag, "ADC continuous pool overflowed %" PRIu32 " time(s)", overflow_count);
  }

  while (running_.load(std::memory_order_relaxed)) {
    uint32_t bytes_read = 0;
    const esp_err_t err = adc_continuous_read(adc_handle_, read_buffer_, read_buffer_bytes_, &bytes_read, 0);
    if (err == ESP_ERR_TIMEOUT) {
      return;
    }
    if (err == ESP_ERR_INVALID_STATE && !running_.load(std::memory_order_relaxed)) {
      return;
    }
    if (err != ESP_OK) {
      ESP_LOGE(kTag, "adc_continuous_read failed: %s", esp_err_to_name(err));
      return;
    }

    ProcessSamples(read_buffer_, bytes_read);
  }
}

void YkLedSensor::ProcessSamples(const uint8_t *data, const uint32_t size)
{
  for (uint32_t offset = 0; offset + SOC_ADC_DIGI_RESULT_BYTES <= size; offset += SOC_ADC_DIGI_RESULT_BYTES) {
    const auto *sample = reinterpret_cast<const adc_digi_output_data_t *>(data + offset);
    if (AdcSampleUnit(*sample) != adc_unit_ || AdcSampleChannel(*sample) != adc_channel_) {
      continue;
    }

    const int raw = static_cast<int>(AdcSampleRaw(*sample));
    RecordRawSample(raw);

    const SampleState sample_state = ClassifyRawSample(raw);
    if (have_last_observed_sample_state_ && sample_state == last_observed_sample_state_) {
      continue;
    }

    have_last_observed_sample_state_ = true;
    last_observed_sample_state_ = sample_state;
    PublishIfStateChanged(sample_state, raw);
  }
}

void YkLedSensor::RecordRawSample(const int raw)
{
#if CONFIG_WHISK_YK_LED_SENSOR_DEBUG_ADC_CHANGES
  if (!have_last_raw_) {
    ESP_LOGI(kTag, "ADC raw initial: gpio=%d raw=%d", static_cast<int>(config_.gpio), raw);
  } else if (std::abs(raw - last_raw_) > 5) {
    ESP_LOGI(kTag, "ADC raw changed: gpio=%d raw=%d previous=%d", static_cast<int>(config_.gpio), raw, last_raw_);
  }
#endif

  have_last_raw_ = true;
  last_raw_ = raw;
}

YkLedSensor::SampleState YkLedSensor::ClassifyRawSample(const int raw) const
{
  if (raw >= config_.led_on_threshold) {
    return SampleState::kLedOn;
  }

  if (raw <= config_.led_off_threshold) {
    return SampleState::kLedOff;
  }

  return SampleState::kUnknown;
}

void YkLedSensor::PublishIfStateChanged(const SampleState sample_state, const int raw)
{
  if (sample_state == SampleState::kUnknown) {
    return;
  }

  const bool next_led_on = sample_state == SampleState::kLedOn;
  if (state_initialized_ && next_led_on == led_on_) {
    return;
  }

  state_initialized_ = true;
  led_on_ = next_led_on;

  YkLedEventData data{};
  data.raw = raw;
  data.led_on = led_on_;

  int32_t id = static_cast<int32_t>(led_on_ ? YkLedEvent::kLedOn : YkLedEvent::kLedOff);
  const esp_err_t err = esp_event_post(WHISK_YKLED_EVENT, id, &data, sizeof(data), pdMS_TO_TICKS(50));
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "Failed to publish YubiKey LED event: %s", esp_err_to_name(err));
  }
}

esp_err_t YkLedSensor::PublishState(const bool led_on, const int raw) const
{
  YkLedEventData data{};
  data.raw = raw;
  data.led_on = led_on;

  const auto id = led_on ? YkLedEvent::kLedOn : YkLedEvent::kLedOff;
  return esp_event_post(WHISK_YKLED_EVENT, static_cast<int32_t>(id), &data, sizeof(data), pdMS_TO_TICKS(50));
}

} // namespace WHISK
