#include <cinttypes>
#include <string_view>

#include <nvs_flash.h>
#include <esp_bt.h>
#include <esp_err.h>
#include <esp_event.h>
#include <esp_log.h>

#include <esp_hid_gap.h>
#include <esp_gattc_api.h>
#include <esp_hidh_gattc.h>

#include <whisk/led_strip.h>
#include <whisk/yk_touch.h>
#include <whisk/ykled_sensor.h>
#include <whisk/pairing_controller.h>
#include <whisk/console_service.h>

#include "ble_hid_host.h"
#include "command_dispatcher.h"
#include "helpers.h"
#include "led_effect_controller.h"

namespace {

using namespace WHISK;

constexpr char kTag[] = "whisk3r::app";
constexpr std::string_view kDefaultTargetDeviceName{CONFIG_WHISK_BLE_TARGET_DEVICE_NAME};

LedStrip led_strip{LedStripConfig{
    .gpio = static_cast<gpio_num_t>(CONFIG_WHISK_LED_STRIP_GPIO),
    .brightness = CONFIG_WHISK_LED_STRIP_BRIGHTNESS,
}};
YkTouch yk_touch{static_cast<gpio_num_t>(CONFIG_WHISK_YK_TOUCH_GPIO)};
YkLedSensor ykled_sensor{YkLedConfig{
    .gpio = static_cast<gpio_num_t>(CONFIG_WHISK_YK_LED_SENSOR_GPIO),
    .led_on_threshold = CONFIG_WHISK_YK_LED_SENSOR_ON_THRESHOLD,
    .led_off_threshold = CONFIG_WHISK_YK_LED_SENSOR_OFF_THRESHOLD,
    .sample_rate_hz = CONFIG_WHISK_YK_LED_SENSOR_SAMPLE_RATE_HZ,
    .read_buffer_samples = CONFIG_WHISK_YK_LED_SENSOR_READ_BUFFER_SAMPLES,
}};
LedEffectController led_effect_controller{led_strip};
CommandDispatcher dispatcher{led_effect_controller, yk_touch};
PairingController pairing_controller;
ConsoleService console_service{pairing_controller};
BleHidHost ble_hid_host{dispatcher, pairing_controller};

bool OnBleSecurityDecision(const esp_hid_ble_security_action_t action, const uint8_t *bda, const uint32_t passkey,
                           void *)
{
  const bool allowed = pairing_controller.ShouldAllowSecurityForPeer(bda);
  const char *action_name = "unknown";
  switch (action) {
  case ESP_HID_BLE_SECURITY_ACTION_SEC_REQ:
    action_name = "sec_req";
    break;
  case ESP_HID_BLE_SECURITY_ACTION_NUMERIC_COMPARISON:
    action_name = "numeric_comparison";
    break;
  case ESP_HID_BLE_SECURITY_ACTION_PASSKEY_REQUEST:
    action_name = "passkey_request";
    break;
  default:
    break;
  }

  static constexpr uint8_t kZeroBda[6] = {};
  const uint8_t *peer = bda != nullptr ? bda : kZeroBda;
  ESP_LOGI(kTag, "BLE security decision: action=%s peer=" ESP_BD_ADDR_STR " passkey=%" PRIu32 " allowed=%s",
           action_name, ESP_BD_ADDR_HEX(peer), passkey, allowed ? "yes" : "no");
  return allowed;
}

void OnHidEvent(void *, esp_event_base_t, const int32_t id, void *event_data)
{
  if (event_data == nullptr) {
    return;
  }

  ble_hid_host.HandleHidEvent(static_cast<esp_hidh_event_t>(id), *static_cast<esp_hidh_event_data_t *>(event_data));
}

void OnYkLedEvent(void *, esp_event_base_t, const int32_t id, void *event_data)
{
  if (event_data == nullptr) {
    return;
  }

  const auto &data = *static_cast<YkLedEventData *>(event_data);
  const auto event = static_cast<YkLedEvent>(id);
  switch (event) {
  case YkLedEvent::kLedOn:
    led_effect_controller.OnYkLedChanged(data);
    break;
  case YkLedEvent::kLedOff:
    led_effect_controller.OnYkLedChanged(data);
    break;
  }

  ESP_LOGI(kTag, "YubiKey LED event: state=%s raw=%d", YkLedEventName(event), data.raw);
}

} // namespace

extern "C" void app_main(void)
{
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_SHUTDOWN_ON_ERROR(nvs_flash_erase(), kTag, "nvs_flash_erase");
    err = nvs_flash_init();
  }
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "nvs_flash_init");

  err = esp_event_loop_create_default();
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "esp_event_loop_create_default");

  err = led_strip.Initialize();
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "led_strip init");

  err = led_effect_controller.Initialize();
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "led_effect_controller init");

  err = yk_touch.Initialize();
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "yk_touch init");

  err = ykled_sensor.Initialize();
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "ykled_sensor init");

  err = esp_event_handler_register(WHISK_YKLED_EVENT, ESP_EVENT_ANY_ID, OnYkLedEvent, nullptr);
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "esp_event_handler_register ykled");

  err = ykled_sensor.Start();
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "ykled_sensor start");

  err = pairing_controller.Initialize(kDefaultTargetDeviceName);
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "pairing_controller init");

  esp_hid_gap_set_ble_security_callback(OnBleSecurityDecision, nullptr);

  ESP_LOGI(kTag, "Initializing HID GAP in mode %d", HID_HOST_MODE);
  err = esp_hid_gap_init(HID_HOST_MODE);
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "esp_hid_gap_init");

  err = esp_ble_gattc_register_callback(esp_hidh_gattc_event_handler);
  ESP_SHUTDOWN_ON_ERROR(err, kTag, "esp_ble_gattc_register_callback");

  {
    esp_hidh_config_t config{};
    config.callback = OnHidEvent;
    config.event_stack_size = 4096;
    config.callback_arg = nullptr;

    err = esp_hidh_init(&config);
    ESP_SHUTDOWN_ON_ERROR(err, kTag, "esp_hidh_init");
  }

  ble_hid_host.Start();

  ESP_LOGI(kTag, "Started");

  err = console_service.Initialize();
  if (err != ESP_OK) {
    ESP_LOGW(kTag, "console_service init failed: %s; continuing without console", esp_err_to_name(err));
  }
}
