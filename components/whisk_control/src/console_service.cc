#include "whisk/console_service.h"

#include <array>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>
#include <fcntl.h>

#include <esp_check.h>
#include <esp_gap_ble_api.h>
#include <esp_log.h>

#if defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
#include <driver/usb_serial_jtag.h>
#include <driver/usb_serial_jtag_vfs.h>
#endif

namespace WHISK {

namespace {

constexpr char kTag[] = "whisk3r::console";
constexpr size_t kMaxCommandLineLength = 128;
constexpr uint32_t kConsoleTaskStackBytes = 4096;
constexpr UBaseType_t kConsoleTaskPriority = tskIDLE_PRIORITY + 1;
constexpr TickType_t kReadIdleDelay = pdMS_TO_TICKS(50);
constexpr size_t kMaxArgs = 12;

} // namespace

ConsoleService::ConsoleService(PairingController &pairing_controller) : pairing_controller_(pairing_controller) {}

esp_err_t ConsoleService::Initialize()
{
  if (task_ != nullptr) {
    return ESP_OK;
  }

#if defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
  usb_serial_jtag_driver_config_t usb_config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
  esp_err_t err = usb_serial_jtag_driver_install(&usb_config);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(kTag, "usb_serial_jtag_driver_install failed: %s", esp_err_to_name(err));
    return err;
  }
  usb_serial_jtag_vfs_use_driver();
#endif

  const int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
  if (flags >= 0) {
    fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
  }

  const BaseType_t created = xTaskCreate(&ConsoleService::ConsoleTaskEntry, "whisk_console", kConsoleTaskStackBytes,
                                         this, kConsoleTaskPriority, &task_);
  if (created != pdPASS) {
    task_ = nullptr;
    ESP_LOGE(kTag, "xTaskCreate failed");
    return ESP_ERR_NO_MEM;
  }

  ESP_LOGI(kTag, "Background console started. Try: whisk3r status");
  return ESP_OK;
}

void ConsoleService::ConsoleTaskEntry(void *context)
{
  static_cast<ConsoleService *>(context)->ConsoleTask();
}

void ConsoleService::ConsoleTask()
{
  std::array<char, kMaxCommandLineLength> line{};
  size_t length = 0;

  while (true) {
    char ch = 0;
    const ssize_t read_count = read(STDIN_FILENO, &ch, 1);
    if (read_count == 1) {
      if (ch == '\r' || ch == '\n') {
        if (length > 0) {
          line[length] = '\0';
          ExecuteLine(line.data());
          length = 0;
        }
        continue;
      }

      if (ch == '\b' || ch == 0x7F) {
        if (length > 0) {
          --length;
        }
        continue;
      }

      if (std::isprint(static_cast<unsigned char>(ch)) && length + 1 < line.size()) {
        line[length++] = ch;
      }
      continue;
    }

    if (read_count < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
      ESP_LOGW(kTag, "console read failed: errno=%d", errno);
    }
    vTaskDelay(kReadIdleDelay);
  }
}

int ConsoleService::ExecuteLine(char *line)
{
  std::array<char *, kMaxArgs> argv{};
  int argc = 0;
  char *cursor = line;

  while (*cursor != '\0' && argc < static_cast<int>(argv.size())) {
    while (std::isspace(*cursor)) {
      ++cursor;
    }
    if (*cursor == '\0') {
      break;
    }

    if (*cursor == '"') {
      ++cursor;
      argv[argc++] = cursor;
      while (*cursor != '\0' && *cursor != '"') {
        ++cursor;
      }
    } else {
      argv[argc++] = cursor;
      while (*cursor != '\0' && !std::isspace(*cursor)) {
        ++cursor;
      }
    }

    if (*cursor != '\0') {
      *cursor = '\0';
      ++cursor;
    }
  }

  if (argc == 0) {
    return 0;
  }

  if (std::strcmp(argv[0], "whisk3r") == 0) {
    return HandleCommand(argc, argv.data());
  }

  std::array<char *, kMaxArgs + 1> shifted_argv{};
  char command_name[] = "whisk3r";
  shifted_argv[0] = command_name;
  for (int index = 0; index < argc; ++index) {
    shifted_argv[index + 1] = argv[index];
  }
  return HandleCommand(argc + 1, shifted_argv.data());
}

int ConsoleService::HandleCommand(const int argc, char **argv)
{
  if (argc < 2) {
    PrintUsage();
    return 1;
  }

  if (std::strcmp(argv[1], "status") == 0) {
    return PrintStatus();
  }

  if (std::strcmp(argv[1], "set-name") == 0) {
    return SetTargetName(argc, argv);
  }

  if (std::strcmp(argv[1], "pairing") == 0) {
    return SetPairingMode(argc, argv);
  }

  PrintUsage();
  return 1;
}

int ConsoleService::PrintStatus() const
{
  const PairingStatusSnapshot status = pairing_controller_.GetStatusSnapshot();

  std::printf("target_name: %s\n", status.target_device_name.c_str());
  std::printf("pairing_mode: %s\n", status.pairing_mode_enabled ? "enabled" : "disabled");

  std::printf("trusted_device: %s\n", status.trusted_device_configured ? "configured" : "not_configured");
  if (status.trusted_device_configured) {
    std::printf("trusted_name: %s\n", status.trusted_device_name.c_str());
    std::printf("trusted_addr: " ESP_BD_ADDR_STR "\n", ESP_BD_ADDR_HEX(status.trusted_bda.data()));
    std::printf("trusted_addr_type: %u\n", static_cast<unsigned>(status.trusted_addr_type));
  }

  std::printf("connection: %s\n", status.connected ? "connected" : "disconnected");
  if (status.connected) {
    std::printf("connected_name: %s\n", status.connected_device_name.c_str());
    std::printf("connected_addr: " ESP_BD_ADDR_STR "\n", ESP_BD_ADDR_HEX(status.connected_bda.data()));
  }

  return 0;
}

int ConsoleService::SetTargetName(const int argc, char **argv)
{
  if (argc < 3) {
    std::printf("usage: whisk3r set-name <device name>\n");
    return 1;
  }

  std::string name = argv[2];
  for (int index = 3; index < argc; ++index) {
    name.append(" ");
    name.append(argv[index]);
  }

  const esp_err_t err = pairing_controller_.SetTargetDeviceName(name);
  if (err != ESP_OK) {
    std::printf("failed to set target name: %s\n", esp_err_to_name(err));
    return 1;
  }

  std::printf("target_name set to: %s\n", name.c_str());
  return 0;
}

int ConsoleService::SetPairingMode(const int argc, char **argv)
{
  if (argc < 3) {
    std::printf("usage: whisk3r pairing <on|off>\n");
    return 1;
  }

  if (std::strcmp(argv[2], "on") == 0) {
    pairing_controller_.EnablePairingMode();
    std::printf("pairing mode enabled\n");
    return 0;
  }

  if (std::strcmp(argv[2], "off") == 0) {
    pairing_controller_.DisablePairingMode();
    std::printf("pairing mode disabled\n");
    return 0;
  }

  std::printf("usage: whisk3r pairing <on|off>\n");
  return 1;
}

void ConsoleService::PrintUsage() const
{
  std::printf("usage:\n");
  std::printf("  whisk3r status\n");
  std::printf("  whisk3r set-name <device name>\n");
  std::printf("  whisk3r pairing <on|off>\n");
}

} // namespace WHISK
