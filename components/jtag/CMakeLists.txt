idf_component_register(
    SRCS "jtag.c" "port/jtag_pins.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "port"
    PRIV_REQUIRES esp_driver_gpio esp_driver_spi esp_hal_gpio esp_timer esp_rom esp_hw_support)
