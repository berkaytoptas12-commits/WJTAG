set(COMPONENT_SRCS
    "DAP.c"
    "DAP_gpio_config.c"
    "DAP_vendor.c"
    "JTAG_DP.c"
    "SWO.c"
    "SW_DP.c"
    "UART.c"
    "cmsis_dap_tcp.c"
    "jtag_bus.c")

# Include the app entrypoint only for the standalone firmware project, so
# other ESP-IDF projects can consume this directory as a component.
if(CMAKE_PROJECT_NAME STREQUAL "cmsis_dap_tcp_esp32")
    list(APPEND COMPONENT_SRCS "main.c")
endif()

set(PRIV_REQUIRES "spi_flash" "esp_driver_gpio" "esp_adc" "esp_app_format"
    "bootloader_support" "esp_hw_support"
    # Display and console: unconditional for the same reason as esp_wifi below.
    "esp_lcd" "esp_driver_spi" "lvgl__lvgl" "espressif__esp_lcd_gc9a01"
    "espressif__esp_linenoise"
    "directc" "jtag" "player" "stm32" "xflash" "esp_http_server" "esp_partition"
    "espressif__mdns")

# esp_wifi unconditional: REQUIRES resolves before sdkconfig is available.
set(REQUIRES
    "lwip" "esp_driver_uart" "esp_event" "esp_timer" "esp_wifi"
    "nvs_flash" "console")

if(CONFIG_ESP_UART_BRIDGE_1_ENABLED OR
   CONFIG_ESP_UART_BRIDGE_2_ENABLED OR
   CONFIG_ESP_UART_BRIDGE_3_ENABLED)
    list(APPEND COMPONENT_SRCS "uart_bridge.c")
endif()

if(CONFIG_ESP_DAP_MANAGE_WIFI)
    list(APPEND COMPONENT_SRCS "wifi.c")
endif()

set(EMBED_TXTFILES)
set(EMBED_FILES)
if(CONFIG_ESP_FPGA_PROGRAMMER_ENABLED)
    list(APPEND COMPONENT_SRCS "fpga_programmer.c" "web_ui.c")
    list(APPEND EMBED_TXTFILES "web/index.html" "web/loader.js")
    file(GLOB bridges RELATIVE ${CMAKE_CURRENT_LIST_DIR}
        ${CMAKE_CURRENT_LIST_DIR}/web/bridges/*.gz)
    list(APPEND EMBED_FILES ${bridges})
endif()

if(CONFIG_ESP_STATUS_DISPLAY_ENABLED)
    list(APPEND COMPONENT_SRCS
        "status_display.c"
        "status_ui.c"
        "fonts/font_tr_14.c"
        "fonts/font_tr_18.c"
        "fonts/font_tr_30.c")
endif()

if(CONFIG_ESP_ADC_STREAM_ENABLED)
    list(APPEND COMPONENT_SRCS "adc_stream.c")
    list(APPEND PRIV_REQUIRES "esp_adc")
endif()

if(CONFIG_ESP_GPIO_CONTROL_ENABLED)
    list(APPEND COMPONENT_SRCS "gpio_control.c")
    list(APPEND PRIV_REQUIRES "esp_hw_support")
endif()

if(CONFIG_ESP_DAP_SERIAL_CONSOLE_ENABLED OR
   CONFIG_ESP_DAP_SOCKET_CONSOLE_ENABLED)
    list(APPEND COMPONENT_SRCS "commands.c")
endif()

if(CONFIG_ESP_DAP_SOCKET_CONSOLE_ENABLED)
    list(APPEND COMPONENT_SRCS "socket_console.c")
    list(APPEND PRIV_REQUIRES "espressif__esp_linenoise")
endif()

if(CONFIG_ESP_PRINT_CPU_USAGE)
    list(APPEND COMPONENT_SRCS "cpu_usage.c")
endif()

if(CONFIG_ESP_DAP_1_LED_RGB OR
   CONFIG_ESP_DAP_2_LED_RGB OR
   CONFIG_ESP_DAP_3_LED_RGB)
    list(APPEND COMPONENT_SRCS "ws2812_led.c")
    list(APPEND PRIV_REQUIRES "esp_driver_rmt" "espressif__led_strip")
endif()

# REQUIRES (not PRIV_REQUIRES): uart_bridge.h exposes driver/uart.h's enum
# types in its public config struct, so dependents need this propagated too.
# The rest are kept alongside it for simplicity.
idf_component_register(SRCS ${COMPONENT_SRCS}
                       PRIV_REQUIRES ${PRIV_REQUIRES}
                       REQUIRES ${REQUIRES}
                       INCLUDE_DIRS "."
                       EMBED_TXTFILES ${EMBED_TXTFILES}
                       EMBED_FILES ${EMBED_FILES})

