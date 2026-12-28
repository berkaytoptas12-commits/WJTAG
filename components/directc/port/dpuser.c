/*
 * SPDX-License-Identifier: MIT
 *
 * ESP32 port of DirectC's user layer. The JTAG waveforms follow dpuser.c from
 * https://github.com/microchip-fpga/directc, Copyright (c) 2023 Microchip
 * Technology Inc.
 */
#include <stdio.h>
#include <string.h>

#include "jtag.h"

#include "dpuser.h"
#include "dpalg.h"
#include "dpcom.h"
#include "dputil.h"
#include "dpjtag.h"
#include "dpG5alg.h"
#include "directc.h"

unsigned char hardware_interface = GPIO_SEL;
unsigned char enable_mss_support = FALSE;

/* Vendor globals without a declaration in a header. */
extern unsigned char current_jtag_state;
extern unsigned long current_block_address;
extern unsigned char current_var_ID;
extern unsigned int g5_prev_failed_component, g5_current_failed_component;
extern unsigned long g5_prev_failed_block, g5_current_failed_block;
extern unsigned int g5_prev_unique_error_code, g5_current_unique_error_code;

static const directc_callbacks_t *cb;

/* --- JTAG ---------------------------------------------------------------- */

/* CHAIN_SUPPORT leaves the four shift functions of dpjtag.c to dpchain.c. We
 * leave that file out and provide them here: same bits, but whole shifts at a
 * time, so that the JTAG layer can use the SPI controller. */

void dp_jtag_init(struct gpio_handle *jtag_gpio)
{
	/* jtag_open() has set TCK and TRSTB high. */
}

void dp_jtag_tms(struct gpio_handle *jtag_gpio, unsigned char tms)
{
	jtag_raw_tms(tms);
}

static void shift(const unsigned char *tdi, unsigned long first_bit, unsigned char *tdo,
		  unsigned int bits, bool terminate)
{
	jtag_raw_shift(tdi, first_bit, tdo, bits, terminate);
	if (terminate && current_jtag_state == JTAG_SHIFT_IR)
		current_jtag_state = JTAG_EXIT1_IR;
	else if (terminate && current_jtag_state == JTAG_SHIFT_DR)
		current_jtag_state = JTAG_EXIT1_DR;
}

void dp_shift_in(struct gpio_handle *jtag_gpio, unsigned long start_bit, unsigned int num_bits,
		 unsigned char tdi_data[], unsigned char terminate)
{
	shift(tdi_data, start_bit, NULL, num_bits, terminate);
}

void dp_shift_in_out(struct gpio_handle *jtag_gpio, unsigned int num_bits, unsigned char tdi_data[],
		     unsigned char tdo_data[])
{
	shift(tdi_data, 0, tdo_data, num_bits, true);
}

/* The image is memory mapped, so a block is always available as a whole. */
void dp_get_and_shift_in(struct gpio_handle *jtag_gpio, unsigned char Variable_ID,
			 unsigned int total_bits_to_shift, unsigned long start_bit_index)
{
	const unsigned char *data = dp_get_data(Variable_ID, start_bit_index);
	shift(data, start_bit_index & 7u, NULL, total_bits_to_shift, true);
}

void dp_get_and_shift_in_out(struct gpio_handle *jtag_gpio, unsigned char Variable_ID,
			     unsigned char total_bits_to_shift, unsigned long start_bit_index,
			     unsigned char *tdo_data)
{
	shift(dp_get_data(Variable_ID, start_bit_index), 0, tdo_data, total_bits_to_shift, true);
}

void dp_delay(unsigned long microseconds)
{
	jtag_delay_us(microseconds);
}

/* --- Log and progress ---------------------------------------------------- */

static void emit(const char *text)
{
	if (cb != NULL && cb->log != NULL)
		cb->log(cb->ctx, text);
}

void dp_report_progress(unsigned char value)
{
	/* The vendor code counts per component, and also while it checks the
	 * CRC. Report the position in the whole file instead. */
	if (opcode != G5M_FRAME_DATA || cb == NULL || cb->progress == NULL)
		return;
	const int percent = (int)((uint64_t)(DataIndex / 8u) * 100u / image_size);
	cb->progress(cb->ctx, percent > 99 ? 99 : percent);
}

void dp_display_text(signed char *text)
{
	emit((const char *)text);
}

static void emit_value(unsigned long value, unsigned int descriptive, const char *hex,
		       const char *dec, const char *chr)
{
	char buf[24];
	snprintf(buf, sizeof(buf), descriptive == HEX ? hex : descriptive == DEC ? dec : chr,
		 descriptive == CHR ? (value & 0xffu) : value);
	emit(buf);
}

void dp_display_value(unsigned long value, unsigned int descriptive)
{
	emit_value(value, descriptive, "%lX", "%lu", "%c");
}

void dp_display_array(unsigned char *outbuf, unsigned int bytes, unsigned int descriptive)
{
	for (unsigned int i = 0u; i < bytes; i++) {
		if ((i != 0u) && (i % 16u) == 0u)
			emit("\r\n");
		emit_value(outbuf[bytes - i - 1u], descriptive, "%02lX ", "%lu ", "%c ");
	}
}

void dp_display_array_reverse(unsigned char *outbuf, unsigned int bytes, unsigned int descriptive)
{
	for (unsigned int i = 0u; i < bytes; i++) {
		if ((i != 0u) && (i % 16u) == 0u)
			emit("\r\n");
		emit_value(outbuf[i], descriptive, "%02lX ", "%lu ", "%c ");
	}
}

/* --- Image --------------------------------------------------------------- */

static uint32_t le32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Same CRC as dp_check_image_crc(): reflected 0x1021, initial value 0. */
static uint16_t crc16(const uint8_t *data, size_t len)
{
	uint16_t table[256];
	for (unsigned i = 0; i < 256; i++) {
		uint16_t c = i;
		for (int k = 0; k < 8; k++)
			c = (c & 1) ? (c >> 1) ^ 0x8408 : c >> 1;
		table[i] = c;
	}
	uint16_t crc = 0;
	while (len--)
		crc = (crc >> 8) ^ table[(crc ^ *data++) & 0xff];
	return crc;
}

bool directc_check_image(const uint8_t *image, size_t available, size_t *size)
{
	static const uint32_t magics[] = {0x69736544u, 0x65746341u, 0x2D4D3547u};
	const size_t min_size = G5M_DEVICE_EXCEPTION_OFFSET + G5M_DEVICE_EXCEPTION_BYTE_LENGTH + 2;

	*size = 0;
	if (available < min_size)
		return false;

	bool known = false;
	for (size_t i = 0; i < sizeof(magics) / sizeof(magics[0]); i++)
		known |= le32(image) == magics[i];
	const uint32_t length = le32(image + IMAGE_SIZE_OFFSET);
	const uint8_t family = image[G5M_DEVICE_FAMILY_OFFSET];
	if (!known || length < min_size || length > available ||
	    (family != G5_FAMILY && family != G5SOC_FAMILY))
		return false;

	/* The vendor code trusts the block table, so check that it stays inside. */
	const uint8_t table = image[HEADER_SIZE_OFFSET];
	if (table == 0u)
		return false;
	const uint8_t blocks = image[table - 1u];
	if (table + (size_t)blocks * BTYES_PER_TABLE_RECORD > length)
		return false;
	for (unsigned i = 0; i < blocks; i++) {
		const uint8_t *record = image + table + i * BTYES_PER_TABLE_RECORD;
		const uint32_t address = le32(record + 1), bytes = le32(record + 5);
		if (address > length || bytes > length - address)
			return false;
	}

	if (crc16(image, length - 2) != (image[length - 2] | image[length - 1] << 8))
		return false;
	*size = length;
	return true;
}

void directc_image_idcode(const uint8_t *image, uint32_t *idcode, uint32_t *mask)
{
	*idcode = le32(image + G5M_ID_OFFSET);
	*mask = le32(image + G5M_ID_MASK_OFFSET);
}

/* --- Entry point --------------------------------------------------------- */

/* The vendor program runs one action per process. Put its globals back to
 * their initial values, or the second run would use the block addresses of
 * an older image and skip the TAP reset. */
static void reset_vendor_state(void)
{
	current_jtag_state = 0u;
	current_block_address = 0u;
	current_var_ID = Header_ID;
	return_bytes = 0u;
	requested_bytes = 0u;
	device_ID = 0u;
	device_rev = 0u;
	device_family = 0u;
	device_exception = 0u;
	core_is_enabled = 0xffu;
	unique_exit_code = 0u;
	DataIndex = 0u;
	opcode = 0u;
	old_progress = 0u;
	new_progress = 0u;
	g5_prev_failed_component = g5_current_failed_component = 0u;
	g5_prev_failed_block = g5_current_failed_block = 0u;
	g5_prev_unique_error_code = g5_current_unique_error_code = 0u;
}

directc_result_t directc_run(directc_action_t action, const uint8_t *image, size_t size,
			     const directc_callbacks_t *callbacks)
{
	/* An explicit list: no path leads to the zeroize action codes. */
	static const unsigned char codes[] = {
		[DIRECTC_DEVICE_INFO] = DP_DEVICE_INFO_ACTION_CODE,
		[DIRECTC_PROGRAM] = DP_PROGRAM_ACTION_CODE,
		[DIRECTC_VERIFY] = DP_VERIFY_ACTION_CODE,
		[DIRECTC_ERASE] = DP_ERASE_ACTION_CODE,
	};
	directc_result_t result = {.error = DPE_ACTION_NOT_SUPPORTED};
	struct gpio_handle handle = {0};

	if ((unsigned)action >= sizeof(codes) / sizeof(codes[0]))
		return result;

	cb = callbacks;
	reset_vendor_state();
	if (action == DIRECTC_IDENTIFY) {
		goto_jtag_state(&handle, JTAG_TEST_LOGIC_RESET, 0u);
		dp_read_idcode(&handle);
		result.idcode = device_ID;
		result.error = (device_ID & 0xfffu) == MICROSEMI_ID ? DPE_SUCCESS : DPE_IDCODE_ERROR;
		cb = NULL;
		return result;
	}
	image_buffer = (unsigned char *)image; /* Only read. */
	image_size = size;
	Action_code = codes[action];

	result.error = dp_top(&handle);

	/* dp_top() reports success if the device family is not handled. */
	if (result.error == DPE_SUCCESS && Action_done == FALSE)
		result.error = DPE_CODE_NOT_ENABLED;
	result.detail = unique_exit_code;
	result.idcode = (device_ID & 0x0fffffffu) | (uint32_t)device_rev << 28;
	cb = NULL;
	return result;
}

const char *directc_error_text(const directc_result_t *result)
{
	switch (result->error) {
	case DPE_SUCCESS:
		return "Başarılı";
	case DPE_IDCODE_ERROR:
		if ((result->idcode & 0xfffu) != MICROSEMI_ID)
			return "FPGA bulunamadı";
		return "Yanlış FPGA dosyası";
	case DPE_CRC_MISMATCH:
	case DPE_DAT_ACCESS_FAILURE:
		return "Dosya bozuk";
	case DPE_POLL_ERROR:
		return "FPGA yanıt vermiyor";
	case DPE_INIT_FAILURE:
		return "Programlama başlamadı";
	case DPE_ERASE_ERROR:
		return "Silme başarısız";
	case DPE_CORE_PROGRAM_ERROR:
		return "Programlama başarısız";
	case DPE_VERIFY_ERROR:
		return "Doğrulama başarısız";
	default:
		return "İşlem başarısız";
	}
}
