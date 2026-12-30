/*
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include "internal.h"

static uint32_t crc32(const uint8_t *data, size_t len)
{
	/* Four bits at a time: small, and fast enough for 14 MB. */
	static const uint32_t table[16] = {
		0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4,
		0x4db26158, 0x5005713c, 0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
		0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
	};
	uint32_t crc = ~0u;
	while (len--) {
		crc ^= *data++;
		crc = crc >> 4 ^ table[crc & 15];
		crc = crc >> 4 ^ table[crc & 15];
	}
	return ~crc;
}

static uint32_t reported_khz;

void player_limit_khz(const player_callbacks_t *cb, uint32_t khz)
{
	jtag_limit_khz(khz);
	if (khz != 0 && khz != reported_khz) {
		char text[64];
		snprintf(text, sizeof(text), "Dosyanın hız sınırı: %lu kHz\n", (unsigned long)khz);
		cb->log(cb->ctx, text);
	}
	reported_khz = khz;
}

static bool inside(uint32_t offset, uint32_t len, uint32_t size)
{
	return offset >= sizeof(player_header_t) && offset <= size && len <= size - offset;
}

static bool header_ok(const player_header_t *h)
{
	return h->magic == PLAYER_MAGIC && h->version == PLAYER_VERSION &&
	       (h->kind == PLAYER_STAPL || h->kind == PLAYER_SVF ||
		h->kind == PLAYER_FIRMWARE || h->kind == PLAYER_XFLASH);
}

bool player_check(const uint8_t *program, size_t available, size_t *size)
{
	player_header_t h;

	*size = 0;
	if (available < sizeof(h))
		return false;
	memcpy(&h, program, sizeof(h));
	if (!header_ok(&h) || h.size < sizeof(h) || h.size > available)
		return false;
	if (!inside(h.code, h.code_len, h.size) || !inside(h.data, h.data_len, h.size) ||
	    !inside(h.info, h.info_len, h.size) ||
	    !inside(h.actions, h.action_count * 4u, h.size) ||
	    h.action_count > PLAYER_MAX_ACTIONS)
		return false;
	if (h.kind == PLAYER_FIRMWARE && (h.code % 4 || h.code_len % 12 || h.code_len == 0))
		return false;
	const size_t start = offsetof(player_header_t, crc) + sizeof(h.crc);
	if (crc32(program + start, h.size - start) != h.crc)
		return false;
	*size = h.size;
	return true;
}

player_result_t player_run(const uint8_t *program, uint32_t action, const player_callbacks_t *cb)
{
	player_header_t h;
	reported_khz = 0;
	memcpy(&h, program, sizeof(h));
	if (h.kind == PLAYER_STAPL)
		return vm_run(program, action, cb);
	if (h.kind != PLAYER_SVF && h.kind != PLAYER_XFLASH)
		return player_result(PLAYER_BAD_PROGRAM, 0);
	return svf_run(program + h.code, h.code_len, h.scan_bytes, cb);
}

player_result_t player_run_stream(const player_callbacks_t *cb)
{
	player_header_t h;
	reported_khz = 0;
	if (!cb->read(cb->ctx, &h, sizeof(h)))
		return player_result(cb->cancelled(cb->ctx) ? PLAYER_CANCELLED : PLAYER_STREAM_LOST, 0);
	if (!header_ok(&h) || h.kind != PLAYER_SVF)
		return player_result(PLAYER_BAD_PROGRAM, 0);
	return svf_run(NULL, 0, h.scan_bytes, cb);
}

const char *player_error_text(const player_result_t *r)
{
	switch (r->error) {
	case PLAYER_OK:
		return "Başarılı";
	case PLAYER_BAD_PROGRAM:
		return "Dosya bozuk";
	case PLAYER_NO_MEMORY:
		return "Bellek yetersiz";
	case PLAYER_MISMATCH:
		return "TDO beklenenden farklı";
	case PLAYER_CANCELLED:
		return "İptal edildi";
	case PLAYER_STREAM_LOST:
		return "Bağlantı koptu";
	case PLAYER_RUNTIME:
		return "STAPL çalışma hatası";
	case PLAYER_EXIT_CODE:
		break;
	}
	/* Exit codes of JESD71, and those that Libero uses. */
	switch (r->detail) {
	case 1: return "JTAG zinciri hatası";
	case 2: return "IDCODE okunamadı";
	case 5: return "Programlama başlamadı";
	case 6: return "Yanlış FPGA dosyası";
	case 7: return "Aygıt sürümü uymuyor";
	case 8: return "Silme başarısız";
	case 9: return "Boşluk kontrolü başarısız";
	case 10: return "Programlama başarısız";
	case 11: return "Doğrulama başarısız";
	case 12: return "Okuma başarısız";
	default: return "Dosya hata bildirdi";
	}
}
