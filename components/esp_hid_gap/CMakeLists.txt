idf_component_register(
SRCS
  "src/esp_hid_gap.cc"

INCLUDE_DIRS
  "include"
REQUIRES
  bt esp_hid
PRIV_REQUIRES
  freertos
)
