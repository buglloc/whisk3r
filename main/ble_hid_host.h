#pragma once

#include <atomic>
#include <array>
#include <string>

#include <esp_hid_gap.h>
#include <esp_hidh.h>

#include <whisk/pairing_controller.h>

#include "ble_command_parser.h"
#include "command_dispatcher.h"

namespace WHISK {

class BleHidHost
{
public:
  BleHidHost(CommandDispatcher &dispatcher, PairingController &pairing_controller);

  void Start();
  void HandleHidEvent(esp_hidh_event_t event, const esp_hidh_event_data_t &event_data);

private:
  static void ScanTaskEntry(void *context);

  void ScheduleScan();
  void ScanLoop();
  bool ScanAndConnect();
  bool IsTargetDevice(const esp_hid_scan_result_t &result) const;
  void LogScanResult(const esp_hid_scan_result_t &result) const;
  void OnOpen(const esp_hidh_event_data_t &event_data);
  void OnBattery(const esp_hidh_event_data_t &event_data) const;
  void OnInput(const esp_hidh_event_data_t &event_data);
  void OnClose(const esp_hidh_event_data_t &event_data);
  void LogDeviceSummary(esp_hidh_dev_t *device) const;

  CommandDispatcher &dispatcher_;
  PairingController &pairing_controller_;
  BleCommandParser parser_{};
  std::atomic_bool scan_task_running_{false};
  std::atomic_bool open_in_progress_{false};
  std::atomic_bool connected_{false};
  std::array<uint8_t, 6> pending_bda_{};
  uint8_t pending_addr_type_{0};
  std::string pending_device_name_;
  esp_hidh_dev_t *current_device_{nullptr};
};

} // namespace WHISK
