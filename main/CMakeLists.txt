idf_component_register(
SRCS
  "main.cc"
  "ble_command_parser.cc"
  "ble_hid_host.cc"
  "command_dispatcher.cc"
  "led_effect_controller.cc"

INCLUDE_DIRS
  "."
REQUIRES
  bt esp_hid esp_hid_gap whisk_control whisk_actuators whisk_sensors
PRIV_REQUIRES
  nvs_flash
)
