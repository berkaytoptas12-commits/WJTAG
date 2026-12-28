/*
 * SPDX-License-Identifier: MIT
 *
 * Virtual machine for compiled STAPL programs.
 *
 * A stack machine with 32-bit integers. Boolean variables are bits in one RAM
 * block; Boolean constants, such as the bitstream, stay in the program. A
 * slice of an array takes two stack entries: the address of its least
 * significant bit and its length, negative if addresses count down.
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"

/* Keep in step with OP in main/web/loader.js. */
enum {
	OP_EXIT = 0x00, OP_PUSH, OP_LOAD, OP_STORE, OP_LOAD_INDEX, OP_STORE_INDEX,
	OP_LOAD_BIT, OP_STORE_BIT,
	OP_ADD = 0x08, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_SHL, OP_SHR, OP_AND, OP_OR, OP_XOR,
	OP_NOT, OP_NEG, OP_LOGIC_NOT, OP_LOGIC_AND, OP_LOGIC_OR,
	OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE,
	OP_ABS, OP_LOG2, OP_SQRT, OP_CEIL_DIV, OP_CEIL_SQRT, OP_FLOOR_LOG2,
	OP_JUMP = 0x28, OP_JUMP_ZERO, OP_CALL, OP_RETURN, OP_NEXT,
	OP_SLICE = 0x30, OP_WHOLE, OP_TO_BITS, OP_TO_INT, OP_COPY, OP_CLEAR_BITS,
	OP_INIT_INTS, OP_CLEAR_INTS, OP_COPY_INTS,
	OP_SCAN = 0x40, OP_END_STATE, OP_STATE, OP_WAIT, OP_FREQUENCY, OP_TRST, OP_PADDING,
	OP_PRINT_TEXT = 0x50, OP_PRINT_INT, OP_PRINT_CHAR, OP_PRINT_BITS, OP_PROGRESS,
};

enum { SCAN_IR = 1, SCAN_CAPTURE = 2, SCAN_COMPARE = 4 };

#define STACK_SIZE    64
#define CALL_DEPTH    32
#define TEMPORARIES   4               /* Results of BOOL(), used in turn. */
#define CONSTANT      0x80000000u     /* Address in the program, not in RAM. */
#define MAX_RAM_BITS  (96u * 1024 * 8)
#define MAX_INT_VARS  8192u
#define MAX_SCAN_BITS (32u * 1024 * 8)
#define MAX_PADDING   256u

typedef struct {
	uint32_t address;
	uint32_t bits;
	bool down;
} slice_t;

typedef struct {
	const player_callbacks_t *cb;
	const uint8_t *code, *data;
	uint32_t code_len, data_bits, pc;
	uint8_t *ram;
	uint32_t ram_bits; /* Including the temporaries. */
	int32_t *vars;
	uint32_t var_count;
	int32_t stack[STACK_SIZE];
	unsigned depth;
	uint32_t calls[CALL_DEPTH];
	unsigned call_depth;
	unsigned temporary;
	uint8_t *tdi, *tdo;
	uint32_t scan_bits; /* Size of these two buffers. */
	struct {
		uint32_t bits;
		uint8_t data[MAX_PADDING / 8];
	} padding[4]; /* PREDR, POSTDR, PREIR, POSTIR */
	jtag_state_t end_state[2];
	bool explicit_progress;
	int percent;
	const char *failure; /* Not NULL: stop. */
	bool no_memory;
} vm_t;

static void fail(vm_t *vm, const char *reason)
{
	if (vm->failure == NULL)
		vm->failure = reason;
}

/* --- Code and stack ------------------------------------------------------ */

static uint8_t fetch(vm_t *vm)
{
	if (vm->pc >= vm->code_len) {
		fail(vm, "kod sonu aşıldı");
		return OP_EXIT;
	}
	return vm->code[vm->pc++];
}

static uint32_t fetch_number(vm_t *vm)
{
	uint32_t value = 0;
	for (int shift = 0; shift < 35; shift += 7) {
		const uint8_t b = fetch(vm);
		value |= (uint32_t)(b & 0x7f) << shift;
		if (!(b & 0x80))
			break;
	}
	return value;
}

static void push(vm_t *vm, int32_t value)
{
	if (vm->depth >= STACK_SIZE)
		fail(vm, "yığın doldu");
	else
		vm->stack[vm->depth++] = value;
}

static int32_t pop(vm_t *vm)
{
	if (vm->depth == 0) {
		fail(vm, "yığın boş");
		return 0;
	}
	return vm->stack[--vm->depth];
}

static int32_t *variable(vm_t *vm, uint32_t index)
{
	static int32_t nowhere;
	if (index < vm->var_count)
		return &vm->vars[index];
	fail(vm, "geçersiz değişken");
	return &nowhere;
}

/* --- Bits ---------------------------------------------------------------- */

static uint32_t space_size(const vm_t *vm, uint32_t address)
{
	return address & CONSTANT ? vm->data_bits : vm->ram_bits;
}

static const uint8_t *space(const vm_t *vm, uint32_t address)
{
	return address & CONSTANT ? vm->data : vm->ram;
}

static void push_slice(vm_t *vm, uint32_t base, uint32_t length, int32_t low, int32_t high)
{
	if (low < 0 || high < 0 || (uint32_t)low >= length || (uint32_t)high >= length) {
		fail(vm, "dizi sınırı aşıldı");
		low = high = 0;
	}
	push(vm, base + low);
	push(vm, high >= low ? high - low + 1 : high - low - 1);
}

static slice_t pop_slice(vm_t *vm)
{
	const int32_t length = pop(vm);
	const uint32_t address = pop(vm);
	slice_t s = {.address = address, .bits = length < 0 ? -(uint32_t)length : length, .down = length < 0};
	const uint32_t bit = address & ~CONSTANT, size = space_size(vm, address);
	const bool ok = bit < size && s.bits > 0 && s.bits <= (s.down ? bit + 1 : size - bit);
	if (!ok) {
		fail(vm, "geçersiz dizi");
		s.address = 0;
		s.bits = 0;
	}
	return s;
}

static bool slice_get(const vm_t *vm, const slice_t *s, uint32_t i)
{
	const uint32_t bit = s->address & ~CONSTANT;
	return i < s->bits && bit_get(space(vm, s->address), s->down ? bit - i : bit + i);
}

/* Shorter sources leave the rest of the destination alone, as in the
 * reference player. */
static void copy_bits(vm_t *vm, const slice_t *to, const slice_t *from)
{
	const uint32_t bits = to->bits < from->bits ? to->bits : from->bits;
	if (to->address & CONSTANT) {
		fail(vm, "sabite yazılamaz");
		return;
	}
	if (!to->down && !from->down && to->address % 8 == 0 && (from->address & 7) == 0) {
		memmove(vm->ram + to->address / 8,
			space(vm, from->address) + (from->address & ~CONSTANT) / 8, bits / 8);
		for (uint32_t i = bits & ~7u; i < bits; i++)
			bit_set(vm->ram, to->address + i, slice_get(vm, from, i));
		return;
	}
	/* The slices may overlap: go in the direction that reads first. */
	const bool backwards = !to->down && !from->down && !(from->address & CONSTANT) &&
			       to->address > from->address;
	for (uint32_t n = 0; n < bits; n++) {
		const uint32_t i = backwards ? bits - 1 - n : n;
		bit_set(vm->ram, to->down ? to->address - i : to->address + i, slice_get(vm, from, i));
	}
}

/* --- JTAG ---------------------------------------------------------------- */

static bool reserve_scan(vm_t *vm, uint32_t bits)
{
	if (bits > MAX_SCAN_BITS) {
		fail(vm, "tarama çok uzun");
		return false;
	}
	if (bits > vm->scan_bits) {
		free(vm->tdi);
		free(vm->tdo);
		vm->tdi = calloc(1, (bits + 7) / 8 + 4);
		vm->tdo = calloc(1, (bits + 7) / 8 + 4);
		vm->scan_bits = bits;
		if (vm->tdi == NULL || vm->tdo == NULL) {
			vm->no_memory = true;
			fail(vm, "bellek yetersiz");
			return false;
		}
	}
	return true;
}

static void scan(vm_t *vm, uint8_t flags)
{
	slice_t mask = {0}, expected = {0}, capture = {0};
	if (flags & SCAN_COMPARE) {
		mask = pop_slice(vm);
		expected = pop_slice(vm);
	}
	if (flags & SCAN_CAPTURE)
		capture = pop_slice(vm);
	if (capture.address & CONSTANT)
		fail(vm, "sabite yazılamaz");
	const slice_t source = pop_slice(vm);
	const int32_t length = pop(vm);
	const bool ir = flags & SCAN_IR;

	if (length < 0)
		fail(vm, "geçersiz tarama uzunluğu");
	if (vm->failure != NULL || !reserve_scan(vm, length))
		return;

	const uint32_t bits = length;
	const uint8_t *tdi;
	if (!source.down && (source.address & 7) == 0 && source.bits >= bits) {
		tdi = space(vm, source.address) + (source.address & ~CONSTANT) / 8;
	} else {
		memset(vm->tdi, 0, (bits + 7) / 8);
		for (uint32_t i = 0; i < bits && i < source.bits; i++)
			bit_set(vm->tdi, i, slice_get(vm, &source, i));
		tdi = vm->tdi;
	}

	uint8_t *tdo = flags & (SCAN_CAPTURE | SCAN_COMPARE) ? vm->tdo : NULL;
	const uint32_t before = vm->padding[ir ? 2 : 0].bits, after = vm->padding[ir ? 3 : 1].bits;
	if (bits + before + after > 0) {
		jtag_scan_begin(ir);
		jtag_scan_shift(vm->padding[ir ? 2 : 0].data, NULL, before, bits + after == 0);
		jtag_scan_shift(tdi, tdo, bits, after == 0);
		jtag_scan_shift(vm->padding[ir ? 3 : 1].data, NULL, after, true);
	}
	jtag_goto(vm->end_state[ir]);

	if (flags & SCAN_CAPTURE)
		for (uint32_t i = 0; i < bits && i < capture.bits; i++)
			bit_set(vm->ram, capture.down ? capture.address - i : capture.address + i,
				bit_get(vm->tdo, i));
	if (flags & SCAN_COMPARE) {
		bool same = true;
		for (uint32_t i = 0; same && i < bits; i++)
			same = !slice_get(vm, &mask, i) || slice_get(vm, &expected, i) == bit_get(vm->tdo, i);
		push(vm, same);
	}

	/* Without PERCENT_DONE exports, the position in the data must do. */
	if (!vm->explicit_progress && (source.address & CONSTANT) && vm->data_bits >= 65536) {
		const int percent = (uint64_t)(source.address & ~CONSTANT) * 100 / vm->data_bits;
		if (percent != vm->percent) {
			vm->percent = percent;
			vm->cb->progress(vm->cb->ctx, percent > 99 ? 99 : percent);
		}
	}
}

static jtag_state_t fetch_state(vm_t *vm, bool stable)
{
	const uint8_t s = fetch(vm);
	if (s >= JTAG_ST_COUNT || (stable && !jtag_is_stable(s))) {
		fail(vm, "geçersiz JTAG durumu");
		return JTAG_ST_RESET;
	}
	return s;
}

static uint32_t positive(vm_t *vm, int32_t value)
{
	if (value < 0)
		fail(vm, "negatif süre");
	return value < 0 ? 0 : value;
}

/* --- Output -------------------------------------------------------------- */

static void print_bits(vm_t *vm)
{
	const slice_t s = pop_slice(vm);
	char text[65];
	unsigned n = 0;
	for (uint32_t digit = (s.bits + 3) / 4; digit-- > 0;) {
		unsigned value = 0;
		for (int b = 3; b >= 0; b--)
			value = value << 1 | slice_get(vm, &s, digit * 4 + b);
		text[n++] = "0123456789ABCDEF"[value];
		if (n == sizeof(text) - 1 || digit == 0) {
			text[n] = '\0';
			vm->cb->log(vm->cb->ctx, text);
			n = 0;
		}
	}
}

static void print_text(vm_t *vm)
{
	const uint32_t offset = fetch_number(vm), length = fetch_number(vm);
	const uint32_t size = vm->data_bits / 8;
	if (offset > size || length > size - offset) {
		fail(vm, "geçersiz metin");
		return;
	}
	char text[65];
	for (uint32_t i = 0; i < length;) {
		unsigned n = 0;
		while (n < sizeof(text) - 1 && i < length)
			text[n++] = vm->data[offset + i++];
		text[n] = '\0';
		vm->cb->log(vm->cb->ctx, text);
	}
}

/* --- Arithmetic ---------------------------------------------------------- */

static int32_t square_root(int32_t n)
{
	int32_t root = 0;
	for (int32_t bit = 1 << 15; bit != 0; bit >>= 1)
		if ((int64_t)(root | bit) * (root | bit) <= n)
			root |= bit;
	return root;
}

static int32_t log2_floor(int32_t n)
{
	int32_t result = 0;
	while (n >>= 1)
		result++;
	return result;
}

static int32_t binary(vm_t *vm, uint8_t op, int32_t a, int32_t b)
{
	const uint32_t ua = a, ub = b;
	switch (op) {
	case OP_ADD: return ua + ub;
	case OP_SUB: return ua - ub;
	case OP_MUL: return ua * ub;
	case OP_DIV:
	case OP_MOD:
	case OP_CEIL_DIV:
		if (b == 0) {
			fail(vm, "sıfıra bölme");
			return 0;
		}
		if (b == -1) /* INT_MIN / -1 would trap. */
			return op == OP_MOD ? 0 : (int32_t)(0u - ua);
		if (op == OP_MOD)
			return a % b;
		return a / b + (op == OP_CEIL_DIV && a % b != 0);
	case OP_SHL: return ub < 32 ? ua << ub : 0;
	case OP_SHR: return ub < 32 ? a >> ub : a < 0 ? -1 : 0;
	case OP_AND: return a & b;
	case OP_OR: return a | b;
	case OP_XOR: return a ^ b;
	case OP_LOGIC_AND: return a && b;
	case OP_LOGIC_OR: return a || b;
	case OP_EQ: return a == b;
	case OP_NE: return a != b;
	case OP_LT: return a < b;
	case OP_GT: return a > b;
	case OP_LE: return a <= b;
	default: return a >= b;
	}
}

static int32_t unary(vm_t *vm, uint8_t op, int32_t a)
{
	switch (op) {
	case OP_NOT: return ~a;
	case OP_NEG: return 0u - (uint32_t)a;
	case OP_LOGIC_NOT: return !a;
	case OP_ABS: return a < 0 ? (int32_t)(0u - (uint32_t)a) : a;
	default:
		break;
	}
	if (a < 0 || (a == 0 && op != OP_SQRT && op != OP_CEIL_SQRT)) {
		fail(vm, "LOG2/SQRT için geçersiz sayı");
		return 0;
	}
	/* LOG2 rounds up unless FLOOR() is around it; SQRT rounds down unless
	 * CEIL() is. */
	const int32_t log = log2_floor(a), root = square_root(a);
	switch (op) {
	case OP_LOG2: return log + ((a & (a - 1)) != 0);
	case OP_FLOOR_LOG2: return log;
	case OP_SQRT: return root;
	default: return root + (root * root < a);
	}
}

/* --- Main loop ----------------------------------------------------------- */

static uint32_t jump_target(vm_t *vm)
{
	const uint32_t target = fetch_number(vm);
	if (target >= vm->code_len) {
		fail(vm, "geçersiz atlama");
		return 0;
	}
	return target;
}

/* Returns false when the program ends. */
static bool execute(vm_t *vm, uint8_t op, int32_t *exit_code)
{
	switch (op) {
	case OP_EXIT:
		*exit_code = pop(vm);
		return false;
	case OP_PUSH: {
		const uint32_t n = fetch_number(vm); /* Zigzag */
		push(vm, (int32_t)(n >> 1 ^ (0u - (n & 1))));
		break;
	}
	case OP_LOAD:
		push(vm, *variable(vm, fetch_number(vm)));
		break;
	case OP_STORE:
		*variable(vm, fetch_number(vm)) = pop(vm);
		break;
	case OP_LOAD_INDEX:
	case OP_STORE_INDEX: {
		const uint32_t base = fetch_number(vm), length = fetch_number(vm);
		const int32_t value = op == OP_STORE_INDEX ? pop(vm) : 0;
		const uint32_t index = pop(vm);
		if (index >= length) {
			fail(vm, "dizi sınırı aşıldı");
			break;
		}
		if (op == OP_LOAD_INDEX)
			push(vm, *variable(vm, base + index));
		else
			*variable(vm, base + index) = value;
		break;
	}
	case OP_LOAD_BIT:
	case OP_STORE_BIT: {
		const uint32_t base = fetch_number(vm), length = fetch_number(vm);
		const int32_t value = op == OP_STORE_BIT ? pop(vm) : 0;
		const int32_t index = pop(vm);
		push_slice(vm, base, length, index, index);
		const slice_t s = pop_slice(vm);
		if (vm->failure != NULL)
			break;
		if (op == OP_LOAD_BIT)
			push(vm, slice_get(vm, &s, 0));
		else if (s.address & CONSTANT)
			fail(vm, "sabite yazılamaz");
		else
			bit_set(vm->ram, s.address, value != 0);
		break;
	}
	case OP_NOT: case OP_NEG: case OP_LOGIC_NOT: case OP_ABS: case OP_LOG2:
	case OP_SQRT: case OP_CEIL_SQRT: case OP_FLOOR_LOG2:
		push(vm, unary(vm, op, pop(vm)));
		break;
	case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD: case OP_SHL:
	case OP_SHR: case OP_AND: case OP_OR: case OP_XOR: case OP_LOGIC_AND:
	case OP_LOGIC_OR: case OP_EQ: case OP_NE: case OP_LT: case OP_GT: case OP_LE:
	case OP_GE: case OP_CEIL_DIV: {
		const int32_t b = pop(vm), a = pop(vm);
		push(vm, binary(vm, op, a, b));
		break;
	}
	case OP_JUMP:
		vm->pc = jump_target(vm);
		break;
	case OP_JUMP_ZERO: {
		const uint32_t target = jump_target(vm);
		if (pop(vm) == 0)
			vm->pc = target;
		break;
	}
	case OP_CALL: {
		const uint32_t target = jump_target(vm);
		if (vm->call_depth >= CALL_DEPTH) {
			fail(vm, "çok fazla iç içe çağrı");
			break;
		}
		vm->calls[vm->call_depth++] = vm->pc;
		vm->pc = target;
		break;
	}
	case OP_RETURN:
		if (vm->call_depth == 0)
			fail(vm, "beklenmeyen dönüş");
		else
			vm->pc = vm->calls[--vm->call_depth];
		break;
	case OP_NEXT: { /* loop variable, limit, step, start of the body */
		int32_t *v = variable(vm, fetch_number(vm));
		const int32_t last = *variable(vm, fetch_number(vm));
		const int32_t step = *variable(vm, fetch_number(vm));
		const uint32_t target = jump_target(vm);
		if ((step > 0 && *v < last) || (step < 0 && *v > last)) {
			*v = (uint32_t)*v + step;
			vm->pc = target;
		}
		break;
	}
	case OP_SLICE: {
		const uint32_t base = fetch_number(vm), length = fetch_number(vm);
		const int32_t low = pop(vm), high = pop(vm);
		push_slice(vm, base, length, low, high);
		break;
	}
	case OP_WHOLE: {
		const uint32_t base = fetch_number(vm), length = fetch_number(vm);
		push(vm, base);
		push(vm, length);
		break;
	}
	case OP_TO_BITS: {
		const uint32_t value = pop(vm);
		const uint32_t base = vm->ram_bits - 32 * (1 + vm->temporary);
		vm->temporary = (vm->temporary + 1) % TEMPORARIES;
		for (int i = 0; i < 32; i++)
			bit_set(vm->ram, base + i, value >> i & 1);
		push(vm, base);
		push(vm, 32);
		break;
	}
	case OP_TO_INT: {
		const slice_t s = pop_slice(vm);
		uint32_t value = 0;
		for (uint32_t i = 0; i < 32; i++)
			value |= (uint32_t)slice_get(vm, &s, i) << i;
		push(vm, value);
		break;
	}
	case OP_COPY: {
		const slice_t from = pop_slice(vm), to = pop_slice(vm);
		if (vm->failure == NULL)
			copy_bits(vm, &to, &from);
		break;
	}
	case OP_CLEAR_BITS: {
		const uint32_t base = fetch_number(vm), length = fetch_number(vm);
		if (base > vm->ram_bits || length > vm->ram_bits - base)
			fail(vm, "geçersiz dizi");
		else
			for (uint32_t i = 0; i < length; i++)
				bit_set(vm->ram, base + i, false);
		break;
	}
	case OP_INIT_INTS:
	case OP_CLEAR_INTS: {
		const uint32_t base = fetch_number(vm), count = fetch_number(vm);
		const uint32_t offset = op == OP_INIT_INTS ? fetch_number(vm) : 0;
		const uint32_t size = vm->data_bits / 8;
		if (base > vm->var_count || count > vm->var_count - base || offset > size ||
		    (op == OP_INIT_INTS && count * 4 > size - offset))
			fail(vm, "geçersiz dizi");
		else if (op == OP_INIT_INTS)
			memcpy(vm->vars + base, vm->data + offset, count * 4);
		else
			memset(vm->vars + base, 0, count * 4);
		break;
	}
	case OP_COPY_INTS: { /* to and from: base, length; both slices on the stack */
		const uint32_t to = fetch_number(vm), to_length = fetch_number(vm);
		const uint32_t from = fetch_number(vm), from_length = fetch_number(vm);
		const int32_t from_last = pop(vm), from_first = pop(vm);
		const int32_t to_last = pop(vm), to_first = pop(vm);
		if ((uint32_t)from_last >= from_length || (uint32_t)from_first >= from_length ||
		    (uint32_t)to_last >= to_length || (uint32_t)to_first >= to_length ||
		    abs(to_last - to_first) != abs(from_last - from_first)) {
			fail(vm, "dizi sınırı aşıldı");
			break;
		}
		const uint32_t count = abs(to_last - to_first) + 1;
		for (uint32_t i = 0; i < count; i++)
			*variable(vm, to + (to_last >= to_first ? to_first + i : to_first - i)) =
				*variable(vm, from + (from_last >= from_first ? from_first + i : from_first - i));
		break;
	}
	case OP_SCAN:
		scan(vm, fetch(vm));
		break;
	case OP_END_STATE: {
		const uint8_t ir = fetch(vm) & 1;
		vm->end_state[ir] = fetch_state(vm, true);
		break;
	}
	case OP_STATE: {
		const jtag_state_t s = fetch_state(vm, false);
		if (vm->failure == NULL)
			jtag_goto(s);
		break;
	}
	case OP_WAIT: {
		const jtag_state_t wait = fetch_state(vm, true), end = fetch_state(vm, true);
		const uint32_t us = positive(vm, pop(vm)), cycles = positive(vm, pop(vm));
		if (vm->failure == NULL) {
			jtag_goto(wait);
			jtag_clocks(cycles);
			jtag_delay_us(us);
			jtag_goto(end);
		}
		break;
	}
	case OP_FREQUENCY:
		player_limit_khz(vm->cb, positive(vm, pop(vm)) / 1000);
		break;
	case OP_TRST: {
		const uint32_t us = positive(vm, pop(vm));
		const uint32_t cycles = positive(vm, pop(vm));
		if (vm->failure == NULL) {
			jtag_trst(false);
			jtag_clocks(cycles);
			jtag_delay_us(us > 0 ? us : 1);
			jtag_trst(true);
		}
		break;
	}
	case OP_PADDING: { /* which, +4: no data; count and data on the stack */
		const uint8_t which_flags = fetch(vm), which = which_flags & 3;
		const slice_t s = which_flags & 4 ? (slice_t){0} : pop_slice(vm);
		const uint32_t bits = positive(vm, pop(vm));
		if (bits > MAX_PADDING) {
			fail(vm, "JTAG zinciri çok uzun");
			break;
		}
		vm->padding[which].bits = bits;
		for (uint32_t i = 0; i < bits; i++) /* Default: ones for IR, zeros for DR. */
			bit_set(vm->padding[which].data, i, i < s.bits ? slice_get(vm, &s, i) : which >= 2);
		break;
	}
	case OP_PRINT_TEXT:
		print_text(vm);
		break;
	case OP_PRINT_INT: {
		char text[16];
		snprintf(text, sizeof(text), "%ld", (long)pop(vm));
		vm->cb->log(vm->cb->ctx, text);
		break;
	}
	case OP_PRINT_CHAR: {
		const uint8_t c = pop(vm);
		const char text[2] = {c >= 32 && c < 127 ? c : ' ', '\0'};
		if (c != 0)
			vm->cb->log(vm->cb->ctx, text);
		break;
	}
	case OP_PRINT_BITS:
		print_bits(vm);
		break;
	case OP_PROGRESS: {
		const int32_t percent = pop(vm);
		vm->explicit_progress = true;
		if (percent >= 0 && percent <= 100)
			vm->cb->progress(vm->cb->ctx, percent);
		break;
	}
	default:
		fail(vm, "bilinmeyen komut");
	}
	return vm->failure == NULL;
}

player_result_t vm_run(const uint8_t *program, uint32_t action, const player_callbacks_t *cb)
{
	player_header_t h;
	memcpy(&h, program, sizeof(h));
	if (action >= h.action_count || h.ram_bits > MAX_RAM_BITS || h.int_vars > MAX_INT_VARS ||
	    h.data_len > INT32_MAX / 8)
		return player_result(PLAYER_BAD_PROGRAM, 0);

	vm_t *vm = calloc(1, sizeof(*vm));
	if (vm == NULL)
		return player_result(PLAYER_NO_MEMORY, 0);
	vm->cb = cb;
	vm->code = program + h.code;
	vm->code_len = h.code_len;
	vm->data = program + h.data;
	vm->data_bits = h.data_len * 8;
	memcpy(&vm->pc, program + h.actions + action * 4, 4);
	vm->ram_bits = ((h.ram_bits + 31) & ~31u) + 32 * TEMPORARIES;
	vm->ram = calloc(1, vm->ram_bits / 8);
	vm->var_count = h.int_vars;
	vm->vars = calloc(h.int_vars + 1, sizeof(int32_t));
	vm->end_state[0] = vm->end_state[1] = JTAG_ST_IDLE;

	int32_t exit_code = 0;
	player_result_t result = player_result(PLAYER_OK, 0);
	if (vm->ram == NULL || vm->vars == NULL) {
		result = player_result(PLAYER_NO_MEMORY, 0);
	} else {
		uint32_t count = 0, at = vm->pc;
		while (true) {
			if (++count % 4096 == 0) {
				jtag_delay_us(0); /* Lets other tasks run. */
				if (cb->cancelled(cb->ctx)) {
					result = player_result(PLAYER_CANCELLED, 0);
					break;
				}
			}
			at = vm->pc;
			if (!execute(vm, fetch(vm), &exit_code))
				break;
		}
		if (vm->failure != NULL) {
			char text[96];
			snprintf(text, sizeof(text), "\nSTAPL hatası: %s (0x%lX)\n", vm->failure, (unsigned long)at);
			cb->log(cb->ctx, text);
			result = player_result(vm->no_memory ? PLAYER_NO_MEMORY : PLAYER_RUNTIME, at);
		} else if (result.error == PLAYER_OK && exit_code != 0) {
			result = player_result(PLAYER_EXIT_CODE, exit_code);
		}
		if (result.error != PLAYER_OK) {
			jtag_trst(true);
			jtag_goto(JTAG_ST_RESET);
		}
	}
	free(vm->tdi);
	free(vm->tdo);
	free(vm->ram);
	free(vm->vars);
	free(vm);
	return result;
}
