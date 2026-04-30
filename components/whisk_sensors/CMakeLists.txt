idf_component_register(
SRCS
  "src/ykled_sensor.cc"

INCLUDE_DIRS
  "include"
REQUIRES
  esp_adc esp_event esp_driver_gpio
)
