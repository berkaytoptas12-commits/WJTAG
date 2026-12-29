idf_component_register(
    SRCS "stm32.c" "dap.c" "port/stm32_port.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "port"
    REQUIRES jtag
    PRIV_REQUIRES esp_driver_gpio esp_hal_gpio esp_timer)
