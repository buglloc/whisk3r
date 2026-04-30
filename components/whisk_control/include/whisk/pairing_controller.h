#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

#include "esp_err.h"

namespace WHISK {

struct PairingStatusSnapshot
{
  std::string target_device_name;
  bool pairing_mode_enabled{false};
  bool trusted_device_configured{false};
  std::string trusted_device_name;
  std::array<uint8_t, 6> trusted_bda{};
  uint8_t trusted_addr_type{0};
  bool connected{false};
  std::string connected_device_name;
  std::array<uint8_t, 6> connected_bda{};
};

class PairingController
{
public:
  PairingController() = default;

  esp_err_t Initialize(std::string_view default_target_name);

  PairingStatusSnapshot GetStatusSnapshot() const;

  std::string GetTargetDeviceName() const;
  esp_err_t SetTargetDeviceName(std::string_view name);

  void EnablePairingMode();
  void DisablePairingMode();
  bool IsPairingModeEnabled() const;

  bool HasTrustedDevice() const;
  bool CanInitiateConnection() const;
  bool IsTrustedBlePeer(const uint8_t *bda, uint8_t addr_type) const;
  bool MatchesTargetName(const char *name) const;
  bool ShouldAllowSecurityForPeer(const uint8_t *bda) const;

  esp_err_t SaveTrustedDevice(const uint8_t *bda, uint8_t addr_type, std::string_view name);

  void SetConnectedDevice(const uint8_t *bda, std::string_view name);
  void ClearConnectedDevice();

private:
  esp_err_t LoadLocked();
  esp_err_t SaveTargetDeviceNameLocked();
  esp_err_t SaveTrustedDeviceLocked();

  mutable std::mutex mutex_;
  std::string target_device_name_;
  bool pairing_mode_enabled_{false};
  bool trusted_device_configured_{false};
  std::array<uint8_t, 6> trusted_bda_{};
  uint8_t trusted_addr_type_{0};
  std::string trusted_device_name_;
  bool connected_{false};
  std::array<uint8_t, 6> connected_bda_{};
  std::string connected_device_name_;
};

} // namespace WHISK
