idf_component_register(
    SRCS "stm32.c" "swd.c" "port/swd_pins.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "port"
    PRIV_REQUIRES esp_driver_gpio esp_hal_gpio esp_timer esp_rom esp_hw_support)
