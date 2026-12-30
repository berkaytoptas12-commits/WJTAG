idf_component_register(
    SRCS "xflash.c"
    INCLUDE_DIRS "include"
    REQUIRES player
    PRIV_REQUIRES jtag)
