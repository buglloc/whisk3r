#include "whisk/pairing_controller.h"

#include <cstring>

#include <esp_gap_ble_api.h>
#include <esp_log.h>
#include <nvs.h>

namespace WHISK {

namespace {

constexpr char kTag[] = "whisk3r::pairing";
constexpr char kNvsNamespace[] = "whisk_ctl";
constexpr char kTargetDeviceNameKey[] = "target_name";
constexpr char kTrustedBdaKey[] = "trusted_bda";
constexpr char kTrustedAddrTypeKey[] = "trusted_type";
constexpr char kTrustedDeviceNameKey[] = "trusted_name";
constexpr std::size_t kMaxTargetDeviceNameLength = 64;

bool IsSameBda(const uint8_t *lhs, const std::array<uint8_t, 6> &rhs)
{
  return lhs != nullptr && std::memcmp(lhs, rhs.data(), rhs.size()) == 0;
}

} // namespace

esp_err_t PairingController::Initialize(const std::string_view default_target_name)
{
  std::lock_guard<std::mutex> lock(mutex_);
  target_device_name_ = std::string(default_target_name);
  pairing_mode_enabled_ = false;
  trusted_device_configured_ = false;
  trusted_device_name_.clear();
  connected_ = false;
  connected_device_name_.clear();
  trusted_bda_.fill(0);
  connected_bda_.fill(0);
  trusted_addr_type_ = 0;
  return LoadLocked();
}

PairingStatusSnapshot PairingController::GetStatusSnapshot() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return PairingStatusSnapshot{
      .target_device_name = target_device_name_,
      .pairing_mode_enabled = pairing_mode_enabled_,
      .trusted_device_configured = trusted_device_configured_,
      .trusted_device_name = trusted_device_name_,
      .trusted_bda = trusted_bda_,
      .trusted_addr_type = trusted_addr_type_,
      .connected = connected_,
      .connected_device_name = connected_device_name_,
      .connected_bda = connected_bda_,
  };
}

std::string PairingController::GetTargetDeviceName() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return target_device_name_;
}

esp_err_t PairingController::SetTargetDeviceName(const std::string_view name)
{
  if (name.empty() || name.size() > kMaxTargetDeviceNameLength) {
    return ESP_ERR_INVALID_ARG;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  target_device_name_ = std::string(name);
  const esp_err_t err = SaveTargetDeviceNameLocked();
  if (err == ESP_OK) {
    ESP_LOGI(kTag, "Target device name set to \"%s\"", target_device_name_.c_str());
  }
  return err;
}

void PairingController::EnablePairingMode()
{
  std::lock_guard<std::mutex> lock(mutex_);
  pairing_mode_enabled_ = true;
  ESP_LOGW(kTag, "Pairing mode enabled");
}

void PairingController::DisablePairingMode()
{
  std::lock_guard<std::mutex> lock(mutex_);
  pairing_mode_enabled_ = false;
  ESP_LOGI(kTag, "Pairing mode disabled");
}

bool PairingController::IsPairingModeEnabled() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return pairing_mode_enabled_;
}

bool PairingController::HasTrustedDevice() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return trusted_device_configured_;
}

bool PairingController::CanInitiateConnection() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return pairing_mode_enabled_ || trusted_device_configured_;
}

bool PairingController::IsTrustedBlePeer(const uint8_t *bda, const uint8_t addr_type) const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return trusted_device_configured_ && addr_type == trusted_addr_type_ && IsSameBda(bda, trusted_bda_);
}

bool PairingController::MatchesTargetName(const char *name) const
{
  if (name == nullptr) {
    return false;
  }

  std::lock_guard<std::mutex> lock(mutex_);
  return target_device_name_ == name;
}

bool PairingController::ShouldAllowSecurityForPeer(const uint8_t *bda) const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return pairing_mode_enabled_ || (trusted_device_configured_ && IsSameBda(bda, trusted_bda_));
}

esp_err_t PairingController::SaveTrustedDevice(const uint8_t *bda, const uint8_t addr_type, const std::string_view name)
{
  if (bda == nullptr) {
    return ESP_ERR_INVALID_ARG;
  }

  std::array<uint8_t, 6> previous_bda{};
  std::array<uint8_t, 6> new_bda{};
  bool had_previous_trusted_device = false;
  std::string saved_name;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    previous_bda = trusted_bda_;
    had_previous_trusted_device = trusted_device_configured_;

    std::memcpy(trusted_bda_.data(), bda, trusted_bda_.size());
    trusted_addr_type_ = addr_type;
    trusted_device_name_ = std::string(name);
    trusted_device_configured_ = true;
    pairing_mode_enabled_ = false;
    new_bda = trusted_bda_;
    saved_name = trusted_device_name_;

    const esp_err_t err = SaveTrustedDeviceLocked();
    if (err != ESP_OK) {
      return err;
    }
  }

  if (had_previous_trusted_device && previous_bda != new_bda) {
    const esp_err_t remove_err = esp_ble_remove_bond_device(previous_bda.data());
    if (remove_err != ESP_OK) {
      ESP_LOGW(kTag, "Failed to remove previous BLE bond for " ESP_BD_ADDR_STR ": %s",
               ESP_BD_ADDR_HEX(previous_bda.data()), esp_err_to_name(remove_err));
    }
  }

  ESP_LOGI(kTag, "Trusted device saved: name=%s addr=" ESP_BD_ADDR_STR " type=%u", saved_name.c_str(),
           ESP_BD_ADDR_HEX(bda), static_cast<unsigned>(addr_type));
  return ESP_OK;
}

void PairingController::SetConnectedDevice(const uint8_t *bda, const std::string_view name)
{
  std::lock_guard<std::mutex> lock(mutex_);
  connected_ = true;
  connected_device_name_ = std::string(name);
  connected_bda_.fill(0);
  if (bda != nullptr) {
    std::memcpy(connected_bda_.data(), bda, connected_bda_.size());
  }
}

void PairingController::ClearConnectedDevice()
{
  std::lock_guard<std::mutex> lock(mutex_);
  connected_ = false;
  connected_device_name_.clear();
  connected_bda_.fill(0);
}

esp_err_t PairingController::LoadLocked()
{
  nvs_handle_t handle = 0;
  esp_err_t err = nvs_open(kNvsNamespace, NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    return ESP_OK;
  }
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "nvs_open failed: %s", esp_err_to_name(err));
    return err;
  }

  size_t target_name_size = 0;
  err = nvs_get_str(handle, kTargetDeviceNameKey, nullptr, &target_name_size);
  if (err == ESP_OK && target_name_size > 0) {
    std::string loaded_name(target_name_size - 1, '\0');
    err = nvs_get_str(handle, kTargetDeviceNameKey, loaded_name.data(), &target_name_size);
    if (err != ESP_OK) {
      nvs_close(handle);
      return err;
    }
    target_device_name_ = loaded_name;
  } else if (err != ESP_ERR_NVS_NOT_FOUND) {
    nvs_close(handle);
    return err;
  }

  size_t trusted_bda_size = trusted_bda_.size();
  err = nvs_get_blob(handle, kTrustedBdaKey, trusted_bda_.data(), &trusted_bda_size);
  if (err == ESP_OK && trusted_bda_size == trusted_bda_.size()) {
    uint8_t addr_type = 0;
    err = nvs_get_u8(handle, kTrustedAddrTypeKey, &addr_type);
    if (err != ESP_OK) {
      nvs_close(handle);
      return err;
    }
    trusted_addr_type_ = addr_type;
    trusted_device_configured_ = true;

    size_t trusted_name_size = 0;
    err = nvs_get_str(handle, kTrustedDeviceNameKey, nullptr, &trusted_name_size);
    if (err == ESP_OK && trusted_name_size > 0) {
      std::string loaded_trusted_name(trusted_name_size - 1, '\0');
      err = nvs_get_str(handle, kTrustedDeviceNameKey, loaded_trusted_name.data(), &trusted_name_size);
      if (err != ESP_OK) {
        nvs_close(handle);
        return err;
      }
      trusted_device_name_ = loaded_trusted_name;
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
      nvs_close(handle);
      return err;
    }
  } else if (err != ESP_ERR_NVS_NOT_FOUND) {
    nvs_close(handle);
    return err;
  }

  nvs_close(handle);

  if (trusted_device_configured_) {
    ESP_LOGI(kTag, "Loaded trusted device: name=%s addr=" ESP_BD_ADDR_STR " type=%u", trusted_device_name_.c_str(),
             ESP_BD_ADDR_HEX(trusted_bda_.data()), static_cast<unsigned>(trusted_addr_type_));
  }

  return ESP_OK;
}

esp_err_t PairingController::SaveTargetDeviceNameLocked()
{
  nvs_handle_t handle = 0;
  esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "nvs_open failed: %s", esp_err_to_name(err));
    return err;
  }

  err = nvs_set_str(handle, kTargetDeviceNameKey, target_device_name_.c_str());
  if (err == ESP_OK) {
    err = nvs_commit(handle);
  }
  nvs_close(handle);
  return err;
}

esp_err_t PairingController::SaveTrustedDeviceLocked()
{
  nvs_handle_t handle = 0;
  esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "nvs_open failed: %s", esp_err_to_name(err));
    return err;
  }

  err = nvs_set_blob(handle, kTrustedBdaKey, trusted_bda_.data(), trusted_bda_.size());
  if (err == ESP_OK) {
    err = nvs_set_u8(handle, kTrustedAddrTypeKey, trusted_addr_type_);
    goto exit;
  }

  if (err == ESP_OK) {
    err = nvs_set_str(handle, kTrustedDeviceNameKey, trusted_device_name_.c_str());
    goto exit;
  }

  if (err == ESP_OK) {
    err = nvs_commit(handle);
    goto exit;
  }

exit:
  nvs_close(handle);
  return err;
}

} // namespace WHISK
