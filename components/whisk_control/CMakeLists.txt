idf_component_register(
SRCS
  "src/console_service.cc"
  "src/pairing_controller.cc"

INCLUDE_DIRS
  "include"
REQUIRES
  bt esp_driver_uart esp_driver_usb_serial_jtag nvs_flash
)
