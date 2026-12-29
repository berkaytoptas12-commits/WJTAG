/*
 * SPDX-License-Identifier: MIT
 *
 * Register facts: ST's CMSIS device headers and reference manuals. The flash
 * is written directly through the debug port, without a loader in RAM.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "stm32.h"
#include "swd.h"
#include "swd_pins.h"

#define FLASH_BASE  0x08000000u

/* Cortex-M */
#define CPUID       0xE000ED00u
#define AIRCR       0xE000ED0Cu
#define DHCSR       0xE000EDF0u
#define DEMCR       0xE000EDFCu
#define DHCSR_KEY   0xA05F0000u
#define C_DEBUGEN   1u
#define C_HALT      2u
#define S_HALT      (1u << 17)
#define VC_CORERESET 1u
#define SYSRESETREQ 0x05FA0004u

#define KEY1        0x45670123u
#define KEY2        0xCDEF89ABu
#define SR_WRPERR   (1u << 4) /* The same bit in all families. */

typedef enum {
	F1, /* F0, F1, F3: pages by address, half words. */
	F4, /* F2, F4, F7: sectors of different size, words. */
	L4, /* L4, G0, G4: numbered pages, double words with ECC. */
	FAMILIES,
} family_t;

static const struct {
	uint32_t keyr, sr, cr, option; /* option: where the protection level is. */
	uint32_t busy, errors, lock, start;
	uint32_t page_erase, mass_erase, program;
	uint8_t unit; /* Bytes per access. */
} regs[FAMILIES] = {
	[F1] = {0x40022004, 0x4002200C, 0x40022010, 0x4002201C, 1u << 0, 0x14, 1u << 7, 1u << 6,
		1u << 1, 1u << 2, 1u << 0, 2},
	/* Erase and program 32 bits at a time: needs 2.7 V or more. */
	[F4] = {0x40023C04, 0x40023C0C, 0x40023C10, 0x40023C14, 1u << 16, 0xF2, 1u << 31, 1u << 16,
		1u << 1 | 2u << 8, 1u << 2 | 2u << 8, 1u << 0 | 2u << 8, 4},
	/* G0 has two more busy bits, reserved in the others. */
	[L4] = {0x40022008, 0x40022010, 0x40022014, 0x40022020, 7u << 16, 0x3FA, 1u << 31, 1u << 16,
		1u << 1, 1u << 2 | 1u << 15, 1u << 0, 4},
};

typedef struct {
	uint16_t dev_id;
	uint16_t max_kb;
	uint8_t family;
	uint8_t page_kb;   /* F4: of the first four sectors. */
	uint32_t size_reg; /* Flash size in KB, 16 bits. */
	const char *name;
} chip_t;

static const chip_t chips[] = {
	{0x412, 32, F1, 1, 0x1FFFF7E0, "STM32F101/102/103x4-x6"},
	{0x410, 128, F1, 1, 0x1FFFF7E0, "STM32F101/102/103x8-xB"},
	{0x414, 512, F1, 2, 0x1FFFF7E0, "STM32F101/103xC-xE"},
	{0x418, 256, F1, 2, 0x1FFFF7E0, "STM32F105/107"},
	{0x420, 128, F1, 1, 0x1FFFF7E0, "STM32F100x4-xB"},
	{0x428, 512, F1, 2, 0x1FFFF7E0, "STM32F100xC-xE"},
	{0x444, 32, F1, 1, 0x1FFFF7CC, "STM32F03x"},
	{0x445, 32, F1, 1, 0x1FFFF7CC, "STM32F04x/F070x6"},
	{0x440, 64, F1, 1, 0x1FFFF7CC, "STM32F05x/F030x8"},
	{0x448, 128, F1, 2, 0x1FFFF7CC, "STM32F07x"},
	{0x442, 256, F1, 2, 0x1FFFF7CC, "STM32F09x/F030xC"},
	{0x422, 256, F1, 2, 0x1FFFF7CC, "STM32F302/303xB-xC"},
	{0x432, 256, F1, 2, 0x1FFFF7CC, "STM32F37x"},
	{0x438, 64, F1, 2, 0x1FFFF7CC, "STM32F303x6-x8/F334"},
	{0x439, 64, F1, 2, 0x1FFFF7CC, "STM32F301/F302x6-x8"},
	{0x446, 512, F1, 2, 0x1FFFF7CC, "STM32F302/303xD-xE"},
	{0x411, 1024, F4, 16, 0x1FFF7A22, "STM32F2"},
	{0x413, 1024, F4, 16, 0x1FFF7A22, "STM32F405/407/415/417"},
	{0x419, 2048, F4, 16, 0x1FFF7A22, "STM32F42x/43x"},
	{0x421, 512, F4, 16, 0x1FFF7A22, "STM32F446"},
	{0x423, 256, F4, 16, 0x1FFF7A22, "STM32F401xB-xC"},
	{0x431, 512, F4, 16, 0x1FFF7A22, "STM32F411"},
	{0x433, 512, F4, 16, 0x1FFF7A22, "STM32F401xD-xE"},
	{0x434, 2048, F4, 16, 0x1FFF7A22, "STM32F469/479"},
	{0x441, 1024, F4, 16, 0x1FFF7A22, "STM32F412"},
	{0x458, 128, F4, 16, 0x1FFF7A22, "STM32F410"},
	{0x463, 1536, F4, 16, 0x1FFF7A22, "STM32F413/423"},
	{0x449, 1024, F4, 32, 0x1FF0F442, "STM32F74x/75x"},
	{0x451, 2048, F4, 32, 0x1FF0F442, "STM32F76x/77x"},
	{0x452, 512, F4, 16, 0x1FF07A22, "STM32F72x/73x"},
	{0x415, 1024, L4, 2, 0x1FFF75E0, "STM32L475/476/486"},
	{0x435, 256, L4, 2, 0x1FFF75E0, "STM32L43x/44x"},
	{0x461, 1024, L4, 2, 0x1FFF75E0, "STM32L496/4A6"},
	{0x462, 512, L4, 2, 0x1FFF75E0, "STM32L45x/46x"},
	{0x464, 128, L4, 2, 0x1FFF75E0, "STM32L41x/42x"},
	{0x456, 64, L4, 2, 0x1FFF75E0, "STM32G05x/G06x"},
	{0x460, 128, L4, 2, 0x1FFF75E0, "STM32G07x/G08x"},
	{0x466, 64, L4, 2, 0x1FFF75E0, "STM32G03x/G04x"},
	{0x467, 512, L4, 2, 0x1FFF75E0, "STM32G0Bx/G0Cx"},
	{0x468, 128, L4, 2, 0x1FFF75E0, "STM32G43x/G44x"},
	{0x469, 512, L4, 4, 0x1FFF75E0, "STM32G47x/G48x"},
	{0x479, 512, L4, 2, 0x1FFF75E0, "STM32G49x/G4Ax"},
};

typedef struct {
	const stm32_callbacks_t *cb;
	stm32_result_t result;
	const chip_t *chip;
	uint32_t size;       /* Of the flash, in bytes. */
	uint32_t page;       /* Not for F4. */
	uint32_t bank2;      /* Offset of the second bank, or ~0. */
	uint32_t bank2_bit;  /* In CR */
	uint32_t bank2_page; /* F4: number of its first sector. */
	uint32_t work, done; /* For the progress. */
	int percent;
	bool stopped;
} job_t;

/* --- Helpers ---------------------------------------------------------------- */

#define LOG(j, ...) \
	do { \
		char text_[112]; \
		snprintf(text_, sizeof(text_), __VA_ARGS__); \
		(j)->cb->log((j)->cb->ctx, text_); \
	} while (0)

static bool fail(job_t *j, stm32_error_t error, uint32_t detail)
{
	if (j->result.error == STM32_OK) {
		/* A dead link explains everything that comes after it. */
		j->result.error = swd_failed() && error > STM32_LINK ? STM32_LINK : error;
		j->result.detail = detail;
	}
	return false;
}

static void advance(job_t *j, uint32_t bytes)
{
	j->done += bytes;
	const int percent = j->work ? (int)((uint64_t)j->done * 100 / j->work) : 0;
	if (percent != j->percent && percent <= 100) {
		j->percent = percent;
		j->cb->progress(j->cb->ctx, percent);
	}
	swd_delay_us(0);
}

/* --- Core ------------------------------------------------------------------- */

static bool wait_halt(void)
{
	const uint32_t start = swd_time_us();
	do {
		if (mem_read32(DHCSR) & S_HALT)
			return true;
		uint32_t dpidr; /* The port can be away during a reset. */
		if (swd_failed())
			swd_connect(&dpidr);
		swd_delay_us(1000);
	} while (swd_time_us() - start < 200000);
	return false;
}

/* With hold, the program cannot switch the SWD pins off before we are in. */
static bool attach(job_t *j, bool hold)
{
	uint32_t dpidr = 0;
	if (hold) {
		pin_nrst(0);
		swd_delay_us(20000);
	}
	bool ok = false;
	for (int i = 0; i < 3 && !ok; i++)
		ok = swd_connect(&dpidr);
	if (ok)
		LOG(j, "SWD: DPIDR %08lX%s\n", (unsigned long)dpidr, hold ? ", NRST basılıyken" : "");
	return ok;
}

/* Stops the core at the first instruction after a reset: nothing has touched
 * the clocks, the caches or the flash controller yet. */
static bool halt_at_reset(void)
{
	mem_write32(DHCSR, DHCSR_KEY | C_DEBUGEN | C_HALT);
	mem_write32(DEMCR, VC_CORERESET);
	if (swd_failed())
		return false;
	mem_write32(AIRCR, SYSRESETREQ);
	swd_clear();
	swd_delay_us(20000);
	return wait_halt();
}

static bool connect(job_t *j, bool halt)
{
	const bool answered = attach(j, false);
	j->stopped = halt;
	if (answered && (!halt || halt_at_reset()))
		return true;
	/* The program sleeps or uses the SWD pins: stop it before it starts. */
	const bool answers_in_reset = attach(j, true);
	if (answers_in_reset) {
		j->stopped = true;
		mem_write32(DHCSR, DHCSR_KEY | C_DEBUGEN | C_HALT);
		mem_write32(DEMCR, VC_CORERESET);
		swd_clear();
	}
	pin_nrst(1);
	swd_delay_us(20000);
	if (answers_in_reset && halt_at_reset())
		return true;
	return fail(j, answered || answers_in_reset ? STM32_NO_HALT : STM32_NOT_FOUND, 0);
}

static void run_target(void)
{
	swd_clear();
	mem_write32(DEMCR, 0);
	mem_write32(DHCSR, DHCSR_KEY | C_DEBUGEN);
	mem_write32(AIRCR, SYSRESETREQ);
	swd_clear();
	swd_delay_us(20000);
	mem_write32(DHCSR, DHCSR_KEY);
}

/* --- Chip ------------------------------------------------------------------- */

static bool identify(job_t *j)
{
	stm32_result_t *r = &j->result;
	const uint32_t cpuid = mem_read32(CPUID), part = cpuid >> 4 & 0xFFF;
	const char *core = part == 0xC20 ? "M0" : part == 0xC60 ? "M0+" : part == 0xC23 ? "M3" :
			   part == 0xC24 ? "M4" : part == 0xC27 ? "M7" : NULL;
	if (swd_failed())
		return fail(j, STM32_LINK, 0);
	if (core == NULL)
		return fail(j, STM32_UNSUPPORTED, cpuid);
	r->idcode = mem_read32(part == 0xC20 || part == 0xC60 ? 0x40015800 : 0xE0042000);
	if (swd_failed())
		return fail(j, STM32_LINK, 0);
	LOG(j, "Çekirdek: Cortex-%s, DBGMCU_IDCODE %08lX\n", core, (unsigned long)r->idcode);

	for (size_t i = 0; i < sizeof(chips) / sizeof(chips[0]) && j->chip == NULL; i++)
		if (chips[i].dev_id == (r->idcode & 0xFFF))
			j->chip = &chips[i];
	const chip_t *c = j->chip;
	if (c == NULL)
		return fail(j, STM32_UNSUPPORTED, r->idcode);

	uint32_t kb = mem_read32(c->size_reg & ~3u) >> (c->size_reg & 2) * 8 & 0xFFFF;
	const uint32_t option = mem_read32(regs[c->family].option);
	if (swd_failed())
		return fail(j, STM32_LINK, 0);
	if (kb == 0 || kb > c->max_kb) {
		LOG(j, "Flash boyutu okunamadı (%lu), en büyüğü varsayıldı\n", (unsigned long)kb);
		kb = c->max_kb;
	}
	j->size = kb * 1024;
	j->page = c->page_kb * 1024u;
	j->bank2 = ~0u;
	snprintf(r->chip, sizeof(r->chip), "%s, %lu KB", c->name, (unsigned long)kb);
	LOG(j, "Çip: %s, sürüm %04lX\n", r->chip, (unsigned long)(r->idcode >> 16));

	/* Two banks; the bits that swap or split them. */
	bool odd = false, protected = false;
	switch (c->family) {
	case F1:
		protected = option & (c->size_reg == 0x1FFFF7E0 ? 1u << 1 : 3u << 1);
		break;
	case F4:
		protected = (option >> 8 & 0xFF) != 0xAA;
		if (c->max_kb == 2048 && c->page_kb == 16) {
			odd = kb == 1024 && (option & 1u << 30);
			if (kb == 2048) {
				j->bank2 = j->size / 2;
				j->bank2_page = 16;
			}
		}
		if (c->dev_id == 0x451)
			odd = !(option & 1u << 29);
		break;
	default:
		protected = (option & 0xFF) != 0xAA;
		j->bank2_bit = 1u << 11;
		if ((c->dev_id == 0x415 || c->dev_id == 0x461) && (kb == 1024 || (option & 1u << 21)))
			j->bank2 = j->size / 2;
		if (c->dev_id == 0x467 && (option & 1u << 21)) {
			j->bank2 = j->size / 2;
			j->bank2_bit = 1u << 13;
			odd = !(option & 1u << 20);
		}
		if (c->dev_id == 0x469 && (option & 1u << 22)) {
			j->page = 2048;
			j->bank2 = c->max_kb * 1024u / 2; /* With a gap in small ones. */
		}
		break;
	}
	LOG(j, "Okuma koruması: %s\n", protected ? "açık" : "kapalı");
	if (protected)
		return fail(j, STM32_PROTECTED, 0);
	if (odd) {
		LOG(j, "Bu flash düzeni (banka seçeneği) desteklenmiyor\n");
		return fail(j, STM32_UNSUPPORTED, r->idcode);
	}
	return true;
}

/* The erase unit around an offset. select: its bits in CR. */
static void find_page(const job_t *j, uint32_t offset, uint32_t *start, uint32_t *length, uint32_t *select)
{
	const uint32_t bank = offset >= j->bank2 ? j->bank2 : 0;
	const uint32_t in_bank = offset - bank;
	uint32_t first, size = j->page, number;

	if (j->chip->family != F4) {
		number = in_bank / size;
		first = number * size;
		*select = j->chip->family == F1 ? 0 : number << 3 | (bank ? j->bank2_bit : 0);
	} else {
		/* Four small sectors, one of 4 times and then all of 8 times the size. */
		if (in_bank < 4 * size) {
			number = in_bank / size;
			first = number * size;
		} else if (in_bank < 8 * size) {
			number = 4;
			first = 4 * size;
			size *= 4;
		} else {
			size *= 8;
			number = 4 + in_bank / size;
			first = in_bank / size * size;
		}
		*select = (number + (bank ? j->bank2_page : 0)) << 3;
	}
	*start = bank + first;
	*length = size;
}

/* First offset in [offset, offset + length) that is not flash, or ~0. */
static uint32_t outside(const job_t *j, uint32_t offset, uint32_t length)
{
	const bool gap = j->bank2 != ~0u && j->bank2 != j->size / 2;
	const uint32_t half = j->size / 2, end = gap ? j->bank2 + half : j->size;
	if (offset >= end)
		return offset;
	if (length > end - offset)
		return end;
	if (gap && offset < j->bank2 && offset + length > half)
		return offset > half ? offset : half;
	return ~0u;
}

/* --- Flash ------------------------------------------------------------------ */

static bool flash_wait(job_t *j, uint32_t address, uint32_t timeout_ms, stm32_error_t error)
{
	const uint32_t start = swd_time_us();
	uint32_t sr;
	while ((sr = mem_read32(regs[j->chip->family].sr)) & regs[j->chip->family].busy) {
		if (swd_time_us() - start > timeout_ms * 1000) {
			LOG(j, "Flash %lu ms içinde bitirmedi\n", (unsigned long)timeout_ms);
			return fail(j, error, address);
		}
		swd_delay_us(timeout_ms > 1000 ? 1000 : 0);
	}
	if (swd_failed())
		return fail(j, STM32_LINK, address);
	if (sr & regs[j->chip->family].errors) {
		LOG(j, "Flash hatası: SR %08lX, adres %08lX\n", (unsigned long)sr, (unsigned long)address);
		return fail(j, sr & SR_WRPERR ? STM32_WRITE_PROTECTED : error, address);
	}
	return true;
}

static bool flash_unlock(job_t *j)
{
	const typeof(regs[0]) *r = &regs[j->chip->family];
	mem_write32(r->sr, r->errors); /* Left by the program before. */
	if (!flash_wait(j, FLASH_BASE, 1000, STM32_ERASE_FAILED))
		return false;
	if (mem_read32(r->cr) & r->lock) {
		mem_write32(r->keyr, KEY1);
		mem_write32(r->keyr, KEY2);
	}
	if (mem_read32(r->cr) & r->lock || swd_failed()) {
		LOG(j, "Flash kilidi açılmadı\n");
		return fail(j, STM32_ERASE_FAILED, FLASH_BASE);
	}
	return true;
}

static void flash_lock(job_t *j)
{
	mem_write32(regs[j->chip->family].cr, regs[j->chip->family].lock);
}

static bool can_have_two_banks(const chip_t *c)
{
	return c->dev_id == 0x415 || c->dev_id == 0x461 || c->dev_id == 0x467 || c->dev_id == 0x469;
}

static bool erase_all(job_t *j)
{
	const typeof(regs[0]) *r = &regs[j->chip->family];
	uint32_t cr = r->mass_erase;
	if (j->chip->family == F4 && j->bank2 != ~0u)
		cr |= 1u << 15;
	if (j->chip->family == L4 && !can_have_two_banks(j->chip))
		cr &= ~(1u << 15);
	LOG(j, "Bütün flash siliniyor\n");
	mem_write32(r->cr, cr);
	mem_write32(r->cr, cr | r->start);
	const bool ok = flash_wait(j, FLASH_BASE, 60000, STM32_ERASE_FAILED);
	mem_write32(r->cr, 0);
	return ok;
}

static bool erase_page(job_t *j, uint32_t offset, uint32_t select)
{
	const typeof(regs[0]) *r = &regs[j->chip->family];
	mem_write32(r->cr, r->page_erase | select);
	if (j->chip->family == F1)
		mem_write32(0x40022014, FLASH_BASE + offset);
	mem_write32(r->cr, r->page_erase | select | r->start);
	const bool ok = flash_wait(j, FLASH_BASE + offset, 10000, STM32_ERASE_FAILED);
	mem_write32(r->cr, 0);
	return ok;
}

static bool check_image(job_t *j, const stm32_image_t *image, uint32_t *bytes, uint32_t *erase)
{
	uint32_t erased_to = 0, previous = 0;
	*bytes = *erase = 0;
	if (image == NULL || image->count == 0)
		return fail(j, STM32_BAD_FILE, 0);
	for (uint32_t i = 0; i < image->count; i++) {
		const stm32_segment_t s = image->segments[i];
		if (s.length == 0 || s.address % 8 || s.length % 8 || s.length > ~s.address ||
		    s.offset > image->data_length || s.length > image->data_length - s.offset ||
		    s.address < previous)
			return fail(j, STM32_BAD_FILE, s.address);
		previous = s.address + s.length;
		if (s.address < FLASH_BASE)
			return fail(j, STM32_RANGE, s.address);
		const uint32_t offset = s.address - FLASH_BASE, bad = outside(j, offset, s.length);
		if (bad != ~0u)
			return fail(j, STM32_RANGE, FLASH_BASE + bad);
		*bytes += s.length;
		for (uint32_t o = offset > erased_to ? offset : erased_to; o < offset + s.length; o = erased_to) {
			uint32_t start, length, select;
			find_page(j, o, &start, &length, &select);
			erased_to = start + length;
			*erase += length;
		}
	}
	return true;
}

static bool erase_pages(job_t *j, const stm32_image_t *image)
{
	uint32_t erased_to = 0, pages = 0;
	for (uint32_t i = 0; i < image->count; i++) {
		const uint32_t offset = image->segments[i].address - FLASH_BASE;
		const uint32_t end = offset + image->segments[i].length;
		for (uint32_t o = offset > erased_to ? offset : erased_to; o < end; o = erased_to) {
			uint32_t start, length, select;
			find_page(j, o, &start, &length, &select);
			if (!erase_page(j, start, select))
				return false;
			erased_to = start + length;
			pages++;
			advance(j, length / 2);
		}
	}
	LOG(j, "%lu sayfa silindi\n", (unsigned long)pages);
	return true;
}

/* Writes or compares, in blocks. */
static bool walk(job_t *j, const stm32_image_t *image, bool write)
{
	const unsigned unit = regs[j->chip->family].unit;
	for (uint32_t i = 0; i < image->count; i++) {
		uint32_t address = image->segments[i].address, left = image->segments[i].length;
		const uint8_t *data = image->data + image->segments[i].offset;
		LOG(j, "%s: %08lX, %lu bayt\n", write ? "Yazılıyor" : "Karşılaştırılıyor",
		    (unsigned long)address, (unsigned long)left);
		while (left > 0) {
			uint32_t n = 1024 - address % 1024;
			if (n > left)
				n = left;
			if (write) {
				mem_write(address, data, n, unit);
				if (!flash_wait(j, address, 1000, STM32_WRITE_FAILED))
					return false;
			} else {
				uint8_t block[1024];
				mem_read(address, block, n);
				if (swd_failed())
					return fail(j, STM32_LINK, address);
				for (uint32_t k = 0; k < n; k++) {
					if (block[k] == data[k])
						continue;
					LOG(j, "Fark: adres %08lX, dosyada %02X, çipte %02X\n",
					    (unsigned long)(address + k), data[k], block[k]);
					return fail(j, STM32_MISMATCH, address + k);
				}
			}
			address += n;
			data += n;
			left -= n;
			advance(j, n);
		}
	}
	return true;
}

static void work(job_t *j, stm32_action_t action, const stm32_image_t *image)
{
	uint32_t bytes = 0, erase = 0;
	if (!connect(j, action != STM32_IDENTIFY) || !identify(j) || action == STM32_IDENTIFY)
		return;
	if (action != STM32_ERASE && !check_image(j, image, &bytes, &erase))
		return;
	if (action == STM32_VERIFY) {
		j->work = bytes;
		walk(j, image, false);
		return;
	}
	if (!flash_unlock(j))
		return;
	if (action == STM32_ERASE) {
		erase_all(j);
	} else {
		j->work = erase / 2 + bytes;
		if (erase_pages(j, image)) {
			mem_write32(regs[j->chip->family].cr, regs[j->chip->family].program);
			walk(j, image, true);
			mem_write32(regs[j->chip->family].cr, 0);
		}
	}
	flash_lock(j);
}

stm32_result_t stm32_run(stm32_action_t action, const stm32_image_t *image, uint32_t khz,
			 const stm32_callbacks_t *cb)
{
	job_t j = {.cb = cb, .percent = -1};
	swd_pins_start(khz);
	work(&j, action, image);
	if (j.stopped && j.result.error != STM32_NOT_FOUND)
		run_target();
	swd_disconnect();
	swd_pins_stop();
	return j.result;
}

const char *stm32_error_text(const stm32_result_t *result)
{
	switch (result->error) {
	case STM32_OK: return "Başarılı";
	case STM32_NOT_FOUND: return "STM32 bulunamadı";
	case STM32_UNSUPPORTED: return "Bu çip desteklenmiyor";
	case STM32_NO_HALT: return "İşlemci durdurulamadı";
	case STM32_LINK: return "SWD bağlantısı koptu";
	case STM32_PROTECTED: return "Okuma koruması açık";
	case STM32_BAD_FILE: return "Dosya bozuk";
	case STM32_RANGE: return "Dosya flash'a sığmıyor";
	case STM32_WRITE_PROTECTED: return "Yazma koruması açık";
	case STM32_ERASE_FAILED: return "Silme başarısız";
	case STM32_WRITE_FAILED: return "Yazma başarısız";
	case STM32_MISMATCH: return "Doğrulama başarısız";
	}
	return "Bilinmeyen hata";
}
