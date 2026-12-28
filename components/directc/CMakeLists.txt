idf_component_register(
    SRCS "port/dpuser.c"
         "vendor/dpalg.c" "vendor/dpcom.c" "vendor/dputil.c"
         "vendor/JTAG/dpjtag.c" "vendor/JTAG/dpchain.c" "vendor/G5Algo/dpG5alg.c"
    INCLUDE_DIRS "port"
    PRIV_INCLUDE_DIRS "vendor" "vendor/JTAG" "vendor/G5Algo" "vendor/SPIFlash"
    PRIV_REQUIRES esp_driver_gpio esp_hal_gpio esp_timer esp_rom)
# Vendor style: signed char strings, set-but-unused variables.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-pointer-sign
    -Wno-unused-but-set-variable -Wno-old-style-definition -Wno-format
    -Wno-parentheses)
