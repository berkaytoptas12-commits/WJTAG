/*
 * SPDX-License-Identifier: MIT
 *
 * ESP32 replacement for DirectC's dpuser.h. Derived from
 * https://github.com/microchip-fpga/directc, Copyright (c) 2023 Microchip
 * Technology Inc.
 */
#ifndef INC_DPUSER_H
#define INC_DPUSER_H

/* Compiler switches of the vendor code. SPI flash, paging and chain support
 * stay off: the image is memory mapped and the FPGA is alone on the bus. */
#define ENABLE_EMBEDDED_SUPPORT
#define ENABLE_DISPLAY
#define ENABLE_GPIO_SUPPORT
#define PERFORM_CRC_CHECK
#define ENABLE_G5_SUPPORT

/* Pins are fixed at build time; the vendor code only passes this around. */
struct gpio_handle {
	int unused;
};

#define DPNULL ((void *)0)
#define TRUE   1U
#define FALSE  0U

#define GPIO_SEL 1u

extern unsigned char *image_buffer;
extern unsigned char hardware_interface;
extern unsigned char enable_mss_support;

void dp_delay(unsigned long microseconds);

void dp_jtag_init(struct gpio_handle *jtag_gpio);
void dp_jtag_tms(struct gpio_handle *jtag_gpio, unsigned char tms);
void dp_jtag_tms_tdi(struct gpio_handle *jtag_gpio, unsigned char tms, unsigned char tdi);
unsigned char dp_jtag_tms_tdi_tdo(struct gpio_handle *jtag_gpio, unsigned char tms, unsigned char tdi);

#define HEX 0u
#define DEC 1u
#define CHR 2u

void dp_display_text(signed char *text);
void dp_display_value(unsigned long value, unsigned int descriptive);
void dp_display_array(unsigned char *value, unsigned int bytes, unsigned int descriptive);
void dp_display_array_reverse(unsigned char *outbuf, unsigned int bytes, unsigned int descriptive);
void dp_report_progress(unsigned char value);

#endif /* INC_DPUSER_H */
