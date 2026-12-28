`vendor/`: https://github.com/microchip-fpga/directc (commit 4803af3, MIT), unmodified.
Left out: dpuser.c/.h and dpchain.c (replaced by `port/`), and the SPI flash sources.

`port/`: shift functions on top of `components/jtag`, log capture and `directc_run()`. The zeroize actions of
the vendor code are deliberately not reachable from here.
