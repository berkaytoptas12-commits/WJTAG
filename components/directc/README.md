`vendor/`: https://github.com/microchip-fpga/directc (commit 4803af3, MIT), unmodified.
Left out: dpuser.c/.h (replaced by `port/`) and the SPI flash sources.

`port/`: ESP32 pins, delays, log capture and `directc_run()`. The zeroize actions of
the vendor code are deliberately not reachable from here.
