#include "ble_hid_host.h"

#include <cinttypes>
#include <cstring>
#include <memory>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_log.h>

#include <esp_hid_gap.h>

namespace WHISK {

namespace {

constexpr char kTag[] = "whisk3r::ble";
constexpr TickType_t kScanRetryDelay = pdMS_TO_TICKS(CONFIG_WHISK_BLE_SCAN_RETRY_DELAY_MS);

using ScanResultsPtr = std::unique_ptr<esp_hid_scan_result_t, void (*)(esp_hid_scan_result_t *)>;

} // namespace

BleHidHost::BleHidHost(CommandDispatcher &dispatcher, PairingController &pairing_controller)
    : dispatcher_(dispatcher), pairing_controller_(pairing_controller)
{
}

void BleHidHost::Start()
{
  ScheduleScan();
}

void BleHidHost::HandleHidEvent(const esp_hidh_event_t event, const esp_hidh_event_data_t &event_data)
{
  switch (event) {
  case ESP_HIDH_OPEN_EVENT:
    OnOpen(event_data);
    break;
  case ESP_HIDH_BATTERY_EVENT:
    OnBattery(event_data);
    break;
  case ESP_HIDH_INPUT_EVENT:
    OnInput(event_data);
    break;
  case ESP_HIDH_CLOSE_EVENT:
    OnClose(event_data);
    break;
  case ESP_HIDH_FEATURE_EVENT:
    ESP_LOGD(kTag, "Feature event received");
    break;
  default:
    ESP_LOGD(kTag, "Unhandled HID event: %" PRIi32, static_cast<int32_t>(event));
    break;
  }
}

void BleHidHost::ScanTaskEntry(void *context)
{
  auto *self = static_cast<BleHidHost *>(context);
  self->ScanLoop();
  self->scan_task_running_.store(false);
  vTaskDelete(nullptr);
}

void BleHidHost::ScheduleScan()
{
  bool expected = false;
  if (!scan_task_running_.compare_exchange_strong(expected, true)) {
    return;
  }

  const BaseType_t task_created = xTaskCreate(&BleHidHost::ScanTaskEntry, "whisk_ble_scan", 6 * 1024, this, 2, nullptr);

  if (task_created != pdPASS) {
    scan_task_running_.store(false);
    ESP_LOGE(kTag, "Failed to create BLE scan task");
  }
}

void BleHidHost::ScanLoop()
{
  bool waiting_for_pairing_logged = false;
  while (!connected_.load() && !open_in_progress_.load()) {
    if (!pairing_controller_.CanInitiateConnection()) {
      if (!waiting_for_pairing_logged) {
        ESP_LOGW(kTag, "No trusted device configured. Waiting for pairing mode via console.");
        waiting_for_pairing_logged = true;
      }
      vTaskDelay(kScanRetryDelay);
      continue;
    }

    waiting_for_pairing_logged = false;
    if (ScanAndConnect()) {
      return;
    }

    vTaskDelay(kScanRetryDelay);
  }
}

bool BleHidHost::ScanAndConnect()
{
  const std::string target_device_name = pairing_controller_.GetTargetDeviceName();
  ESP_LOGI(kTag, "Scanning for BLE HID device \"%.*s\" for %d second(s)", static_cast<int>(target_device_name.size()),
           target_device_name.c_str(), CONFIG_WHISK_BLE_SCAN_DURATION_SECONDS);

  size_t results_len = 0;
  esp_hid_scan_result_t *raw_results = nullptr;
  const esp_err_t err = esp_hid_scan(CONFIG_WHISK_BLE_SCAN_DURATION_SECONDS, &results_len, &raw_results);
  ScanResultsPtr results(raw_results, esp_hid_scan_results_free);

  if (err != ESP_OK) {
    ESP_LOGE(kTag, "esp_hid_scan failed: %s", esp_err_to_name(err));
    return false;
  }

  if (results_len == 0 || results == nullptr) {
    ESP_LOGW(kTag, "No HID devices found during scan");
    return false;
  }

  const esp_hid_scan_result_t *best_match = nullptr;
  for (auto *result = results.get(); result != nullptr; result = result->next) {
    LogScanResult(*result);
    if (IsTargetDevice(*result) && (best_match == nullptr || result->rssi > best_match->rssi)) {
      best_match = result;
    }
  }

  if (best_match == nullptr) {
    ESP_LOGW(kTag, "Target device \"%.*s\" not found", static_cast<int>(target_device_name.size()),
             target_device_name.c_str());
    return false;
  }

  std::memcpy(pending_bda_.data(), best_match->bda, pending_bda_.size());
  pending_addr_type_ = best_match->ble.addr_type;
  pending_device_name_ = best_match->name != nullptr ? best_match->name : "";
  open_in_progress_.store(true);
  if (esp_hidh_dev_open(const_cast<uint8_t *>(best_match->bda), best_match->transport, best_match->ble.addr_type) ==
      nullptr) {
    open_in_progress_.store(false);
    pending_bda_.fill(0);
    pending_addr_type_ = 0;
    pending_device_name_.clear();
    ESP_LOGE(kTag, "esp_hidh_dev_open returned nullptr");
    return false;
  }

  ESP_LOGI(kTag, "Connection requested for %s (" ESP_BD_ADDR_STR ")", pending_device_name_.c_str(),
           ESP_BD_ADDR_HEX(best_match->bda));
  return true;
}

bool BleHidHost::IsTargetDevice(const esp_hid_scan_result_t &result) const
{
  if (result.transport != ESP_HID_TRANSPORT_BLE) {
    return false;
  }

  if (pairing_controller_.IsPairingModeEnabled()) {
    return result.name != nullptr && pairing_controller_.MatchesTargetName(result.name);
  }

  return pairing_controller_.HasTrustedDevice() &&
         pairing_controller_.IsTrustedBlePeer(result.bda, result.ble.addr_type);
}

void BleHidHost::LogScanResult(const esp_hid_scan_result_t &result) const
{
  const uint16_t appearance = result.transport == ESP_HID_TRANSPORT_BLE ? result.ble.appearance : 0U;
  ESP_LOGI(kTag, "Scan result: transport=%s addr=" ESP_BD_ADDR_STR " rssi=%d usage=%s appearance=0x%04X name=%s",
           result.transport == ESP_HID_TRANSPORT_BLE ? "BLE" : "BT", ESP_BD_ADDR_HEX(result.bda), result.rssi,
           esp_hid_usage_str(result.usage), appearance, result.name != nullptr ? result.name : "");
}

void BleHidHost::OnOpen(const esp_hidh_event_data_t &event_data)
{
  open_in_progress_.store(false);
  if (event_data.open.status != ESP_OK || event_data.open.dev == nullptr) {
    ESP_LOGE(kTag, "Device open failed: %s", esp_err_to_name(event_data.open.status));
    pending_bda_.fill(0);
    pending_addr_type_ = 0;
    pending_device_name_.clear();
    ScheduleScan();
    return;
  }

  connected_.store(true);
  current_device_ = event_data.open.dev;
  parser_.Reset();

  const char *device_name = esp_hidh_dev_name_get(event_data.open.dev);
  pairing_controller_.SetConnectedDevice(esp_hidh_dev_bda_get(event_data.open.dev),
                                         device_name != nullptr ? device_name : pending_device_name_);
  if (pairing_controller_.IsPairingModeEnabled()) {
    const esp_err_t err = pairing_controller_.SaveTrustedDevice(
        pending_bda_.data(), pending_addr_type_, device_name != nullptr ? device_name : pending_device_name_);
    if (err != ESP_OK) {
      ESP_LOGE(kTag, "Failed to persist trusted device: %s", esp_err_to_name(err));
    }
  }
  pending_bda_.fill(0);
  pending_addr_type_ = 0;
  pending_device_name_.clear();

  ESP_LOGI(kTag, "Connected to %s", device_name != nullptr ? device_name : "<unnamed>");
  LogDeviceSummary(event_data.open.dev);
}

void BleHidHost::OnBattery(const esp_hidh_event_data_t &event_data) const
{
  const char *device_name = esp_hidh_dev_name_get(event_data.battery.dev);
  ESP_LOGI(kTag, "Battery update from %s: %u%%", device_name != nullptr ? device_name : "<unnamed>",
           event_data.battery.level);
}

void BleHidHost::OnInput(const esp_hidh_event_data_t &event_data)
{
  uint16_t raw_usage = 0;
  if (event_data.input.data != nullptr && event_data.input.length >= 2) {
    raw_usage =
        static_cast<uint16_t>(event_data.input.data[0]) | (static_cast<uint16_t>(event_data.input.data[1]) << 8U);
  }

  ESP_LOGI(kTag, "Input: usage=%s map=%u report=%u len=%u raw=0x%04X", esp_hid_usage_str(event_data.input.usage),
           event_data.input.map_index, event_data.input.report_id, event_data.input.length, raw_usage);

  const auto command = parser_.Parse(event_data.input.usage, event_data.input.data, event_data.input.length);
  if (!command.has_value()) {
    return;
  }

  dispatcher_.Dispatch(command.value());
}

void BleHidHost::OnClose(const esp_hidh_event_data_t &event_data)
{
  connected_.store(false);
  open_in_progress_.store(false);
  parser_.Reset();
  pairing_controller_.ClearConnectedDevice();
  pending_bda_.fill(0);
  pending_addr_type_ = 0;
  pending_device_name_.clear();

  const char *device_name = event_data.close.dev != nullptr ? esp_hidh_dev_name_get(event_data.close.dev) : nullptr;
  ESP_LOGW(kTag, "Connection closed for %s, reason=%d", device_name != nullptr ? device_name : "<unnamed>",
           event_data.close.reason);

  current_device_ = nullptr;
  if (event_data.close.dev != nullptr) {
    const esp_err_t err = esp_hidh_dev_free(event_data.close.dev);
    if (err != ESP_OK) {
      ESP_LOGE(kTag, "esp_hidh_dev_free failed: %s", esp_err_to_name(err));
    }
  }

  ScheduleScan();
}

void BleHidHost::LogDeviceSummary(esp_hidh_dev_t *device) const
{
  if (device == nullptr) {
    return;
  }

  const char *device_name = esp_hidh_dev_name_get(device);
  ESP_LOGI(kTag, "Device summary: name=%s addr=" ESP_BD_ADDR_STR " vid=0x%04X pid=0x%04X usage=%s",
           device_name != nullptr ? device_name : "<unnamed>", ESP_BD_ADDR_HEX(esp_hidh_dev_bda_get(device)),
           esp_hidh_dev_vendor_id_get(device), esp_hidh_dev_product_id_get(device),
           esp_hid_usage_str(esp_hidh_dev_usage_get(device)));
}

} // namespace WHISK
