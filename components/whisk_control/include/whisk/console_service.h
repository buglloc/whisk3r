#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "whisk/pairing_controller.h"

namespace WHISK {

class ConsoleService
{
public:
  explicit ConsoleService(PairingController &pairing_controller);

  esp_err_t Initialize();

private:
  static void ConsoleTaskEntry(void *context);

  void ConsoleTask();
  int ExecuteLine(char *line);
  int HandleCommand(int argc, char **argv);
  int PrintStatus() const;
  int SetTargetName(int argc, char **argv);
  int SetPairingMode(int argc, char **argv);
  void PrintUsage() const;

  PairingController &pairing_controller_;
  TaskHandle_t task_{nullptr};
};

} // namespace WHISK
