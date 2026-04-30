idf_component_register(
SRCS
  "src/led_strip.cc"
  "src/yk_touch.cc"

INCLUDE_DIRS
  "include"
REQUIRES
  esp_driver_gpio esp_timer led_strip
)
