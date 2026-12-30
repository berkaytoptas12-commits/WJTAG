// SPDX-License-Identifier: MIT
//
// Compiles SVF and STAPL files to the binary format in docs/program-format.md.
// Runs in the browser as a worker, and in Node.js for the tests. The board only
// gets the result: a STAPL file for an MPF300 would not fit into its flash.
'use strict';

const STATES = ['RESET', 'IDLE', 'DRSELECT', 'DRCAPTURE', 'DRSHIFT', 'DREXIT1', 'DRPAUSE', 'DREXIT2',
  'DRUPDATE', 'IRSELECT', 'IRCAPTURE', 'IRSHIFT', 'IREXIT1', 'IRPAUSE', 'IREXIT2', 'IRUPDATE'];
const STABLE = ['RESET', 'IDLE', 'DRPAUSE', 'IRPAUSE'];
const KIND_STAPL = 1, KIND_SVF = 2, KIND_FIRMWARE = 3, KIND_XFLASH = 4;
const HEADER_SIZE = 56;

class FileError extends Error {
  constructor(text, line) { super(line ? `Satır ${line}: ${text}` : text); }
}

// --- Output ----------------------------------------------------------------

class Bytes {
  constructor() { this.buf = new Uint8Array(1024); this.length = 0; }
  reserve(n) {
    if (this.length + n <= this.buf.length) return;
    const next = new Uint8Array(Math.max(this.buf.length * 2, this.length + n));
    next.set(this.buf.subarray(0, this.length));
    this.buf = next;
  }
  byte(b) { this.reserve(1); this.buf[this.length++] = b; }
  data(d) { this.reserve(d.length); this.buf.set(d, this.length); this.length += d.length; }
  number(n) { // Unsigned 32 bit, 7 bits per byte
    n >>>= 0;
    while (n > 127) { this.byte(n & 127 | 128); n >>>= 7; }
    this.byte(n);
  }
  result() { return this.buf.subarray(0, this.length); }
}

const CRC_TABLE = new Uint32Array(256).map((_, i) => {
  for (let k = 0; k < 8; k++) i = i & 1 ? i >>> 1 ^ 0xedb88320 : i >>> 1;
  return i;
});
function crc32(data) {
  let c = -1;
  for (let i = 0; i < data.length; i++) c = c >>> 8 ^ CRC_TABLE[(c ^ data[i]) & 255];
  return ~c >>> 0;
}

function header(kind, f) {
  const h = new DataView(new ArrayBuffer(HEADER_SIZE));
  h.setUint32(0, 0x47544A57, true); // "WJTG"
  h.setUint8(4, 1);
  h.setUint8(5, kind);
  h.setUint16(6, f.actionCount || 0, true);
  [f.size, 0, f.code, f.codeLength, f.data, f.dataLength, f.info, f.infoLength, f.actions, f.ramBits, f.intVars, f.scanBytes]
    .forEach((v, i) => h.setUint32(8 + 4 * i, v || 0, true));
  return new Uint8Array(h.buffer);
}

function program(kind, code, data, info, actions, extra) {
  const infoBytes = new TextEncoder().encode(JSON.stringify(info));
  const pad = n => (4 - n % 4) % 4;
  const f = {...extra, code: HEADER_SIZE, codeLength: code.length};
  f.actions = f.code + code.length + pad(code.length);
  f.actionCount = actions.length;
  f.info = f.actions + 4 * actions.length;
  f.infoLength = infoBytes.length;
  f.data = f.info + infoBytes.length + pad(infoBytes.length);
  f.dataLength = data.length;
  f.size = f.data + data.length;
  const out = new Uint8Array(f.size);
  out.set(header(kind, f));
  out.set(code, f.code);
  const view = new DataView(out.buffer);
  actions.forEach((a, i) => view.setUint32(f.actions + 4 * i, a, true));
  out.set(infoBytes, f.info);
  out.set(data, f.data);
  view.setUint32(12, crc32(out.subarray(16)), true);
  return out;
}

// --- Bit strings -----------------------------------------------------------
// {bits, data}: bit 0 of byte 0 is the least significant bit, shifted first.

const NIBBLE = new Uint8Array(256).fill(255);
for (let i = 0; i < 16; i++) {
  NIBBLE['0123456789ABCDEF'.charCodeAt(i)] = i;
  NIBBLE['0123456789abcdef'.charCodeAt(i)] = i;
}
const isSpace = c => c === 32 || (c >= 9 && c <= 13);

// Hexadecimal digits in src[from..to), most significant first.
function parseHex(src, from, to, line) {
  let digits = 0;
  for (let i = from; i < to; i++) if (!isSpace(src[i])) digits++;
  const data = new Uint8Array(digits + 1 >> 1);
  for (let i = to - 1, d = 0; i >= from; i--) {
    if (isSpace(src[i])) continue;
    const v = NIBBLE[src[i]];
    if (v > 15) throw new FileError(`geçersiz onaltılık karakter '${String.fromCharCode(src[i])}'`, line);
    data[d >> 1] |= d & 1 ? v << 4 : v;
    d++;
  }
  return {bits: digits * 4, data};
}

function getBit(b, i) { return b.data[i >> 3] >> (i & 7) & 1; }

// Exactly n bits: cut, or filled with zeros.
function resize(b, n) {
  const data = new Uint8Array(n + 7 >> 3);
  data.set(b.data.subarray(0, Math.min(data.length, b.data.length)));
  if (n & 7) data[data.length - 1] &= (1 << (n & 7)) - 1;
  return {bits: n, data};
}

function ones(n) { return resize({bits: n, data: new Uint8Array(n + 7 >> 3).fill(255)}, n); }
function zeros(n) { return {bits: n, data: new Uint8Array(n + 7 >> 3)}; }

// parts[0] is shifted first.
function join(parts) {
  parts = parts.filter(p => p.bits > 0);
  if (parts.length === 1) return parts[0];
  const total = parts.reduce((n, p) => n + p.bits, 0), out = zeros(total);
  let pos = 0;
  for (const p of parts) {
    const shift = pos & 7, base = pos >> 3;
    for (let i = 0; i < p.data.length; i++) {
      out.data[base + i] |= p.data[i] << shift;
      if (shift && base + i + 1 < out.data.length) out.data[base + i + 1] |= p.data[i] >> 8 - shift;
    }
    pos += p.bits;
  }
  return out;
}

const equal = (a, b) => a.length === b.length && a.every((v, i) => v === b[i]);

// ACA: "Advanced Compression Algorithm" of JESD71. Six bits per character,
// then a byte count, then literal groups of three bytes and repetitions.
function parseAca(src, from, to, line) {
  const packed = new Uint8Array(Math.ceil((to - from) * 6 / 8) + 4);
  let n = 0;
  for (let i = from; i < to; i++) {
    const c = src[i];
    if (isSpace(c)) continue;
    const v = c >= 48 && c <= 57 ? c - 48 : c >= 65 && c <= 90 ? c - 55 : c >= 97 && c <= 122 ? c - 61 : c === 95 ? 62 : c === 64 ? 63 : -1;
    if (v < 0) throw new FileError(`geçersiz sıkıştırılmış veri karakteri '${String.fromCharCode(c)}'`, line);
    packed[n >> 3] |= v << (n & 7);
    packed[(n >> 3) + 1] |= v >> 8 - (n & 7);
    n += 6;
  }
  let pos = 0;
  const read = bits => { // At most 13 bits
    if (pos + bits > n + 7) throw new FileError('sıkıştırılmış veri eksik', line);
    const i = pos >> 3, v = (packed[i] | packed[i + 1] << 8 | packed[i + 2] << 16) >> (pos & 7) & (1 << bits) - 1;
    pos += bits;
    return v;
  };
  const size = read(8) + read(8) * 256 + read(8) * 65536 + read(8) * 16777216;
  if (size > 256 << 20) throw new FileError('sıkıştırılmış veri bozuk', line);
  const out = new Uint8Array(size);
  for (let i = 0; i < size;) {
    if (!read(1)) {
      for (let k = 0; k < 3 && i < size; k++) out[i++] = read(8);
    } else {
      const window = Math.min(i, 8191);
      const offset = read(window === 0 ? 1 : 32 - Math.clz32(window));
      const length = read(8);
      if (offset > i || length === 0) throw new FileError('sıkıştırılmış veri bozuk', line);
      for (let k = 0; k < length && i < size; k++, i++) out[i] = offset ? out[i - offset] : 0;
    }
  }
  return {bits: size * 8, data: out};
}

// --- STAPL: words ----------------------------------------------------------

const isDigit = c => c >= 48 && c <= 57;
const isLetter = c => (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95;

function lex(src) {
  const tokens = [];
  let i = 0, line = 1;
  const text = (a, b) => { let s = ''; for (let k = a; k < b; k++) s += String.fromCharCode(src[k]); return s; };
  while (i < src.length) {
    const c = src[i], start = i, at = line;
    if (c === 10) { line++; i++; }
    else if (isSpace(c)) i++;
    else if (c === 39) { while (i < src.length && src[i] !== 10 && src[i] !== 13) i++; } // ' comment
    else if (c === 34) {
      for (i++; i < src.length && src[i] !== 34; i++) if (src[i] === 10) line++;
      if (i >= src.length) throw new FileError('tırnak kapanmamış', at);
      tokens.push({t: 'str', v: text(start + 1, i++), line: at});
    } else if (c === 36 || c === 35 || c === 64) { // $ # @
      const ok = c === 36 ? x => NIBBLE[x] < 16 : c === 35 ? x => x === 48 || x === 49 : x => isDigit(x) || isLetter(x) || x === 64;
      let end = ++i;
      for (; i < src.length && (ok(src[i]) || isSpace(src[i])); i++) {
        if (src[i] === 10) line++;
        if (!isSpace(src[i])) end = i + 1;
      }
      let v;
      if (c === 36) v = parseHex(src, start + 1, end, at);
      else if (c === 64) v = parseAca(src, start + 1, end, at);
      else {
        const digits = src.subarray(start + 1, end).filter(x => !isSpace(x)).reverse();
        v = zeros(digits.length);
        digits.forEach((d, k) => { v.data[k >> 3] |= (d & 1) << (k & 7); });
      }
      if (v.bits === 0) throw new FileError('boş dizi verisi', at);
      tokens.push({t: 'bits', v, line: at});
    } else if (isDigit(c)) {
      while (isDigit(src[i])) i++;
      const v = Number(text(start, i));
      if (v > 0xffffffff) throw new FileError('sayı çok büyük', at);
      tokens.push({t: 'num', v: v | 0, line: at});
    } else if (isLetter(c)) {
      while (i < src.length && (isLetter(src[i]) || isDigit(src[i]) || src[i] === 36)) i++;
      tokens.push({t: 'id', v: text(start, i).toUpperCase(), line: at});
    } else {
      const two = text(i, i + 2);
      const v = ['&&', '||', '==', '!=', '<=', '>=', '<<', '>>', '..'].includes(two) ? two : two[0];
      if (!'&|=!<>.~^+-*/%()[],;:'.includes(v[0])) throw new FileError(`beklenmeyen karakter '${v}'`, at);
      i += v.length;
      tokens.push({t: 'op', v, line: at});
    }
  }
  return tokens;
}

// The CRC at the end covers everything before the CRC statement, without
// carriage returns.
function staplCrcOk(src) {
  let end = src.length;
  const tail = String.fromCharCode(...src.subarray(Math.max(0, end - 200)));
  const m = /(^|\n|;)\s*CRC\s+([0-9A-Fa-f]{4})\s*;\s*$/i.exec(tail);
  if (!m) return null; // No CRC in the file
  end = end - tail.length + tail.toUpperCase().lastIndexOf('CRC');
  const table = new Uint16Array(256).map((_, i) => { for (let k = 0; k < 8; k++) i = i & 1 ? i >> 1 ^ 0x8408 : i >> 1; return i; });
  const crcTo = n => { let c = 0xffff; for (let i = 0; i < n; i++) if (src[i] !== 13) c = c >> 8 ^ table[(c ^ src[i]) & 255]; return ~c & 0xffff; };
  const want = parseInt(m[2], 16);
  if (want === 0) return null; // Written by hand
  // Up to CRC, with or without the line feed in front of it.
  if (crcTo(end) === want) return true;
  let before = end;
  while (before > 0 && isSpace(src[before - 1])) if (crcTo(--before) === want) return true;
  return false;
}

// --- STAPL: syntax ---------------------------------------------------------

const PRECEDENCE = [['||'], ['&&'], ['|'], ['^'], ['&'], ['==', '!='], ['<', '<=', '>', '>='], ['<<', '>>'], ['+', '-'], ['*', '/', '%']];
const FUNCTIONS = ['INT', 'BOOL', 'CHR$', 'ABS', 'LOG2', 'SQRT', 'CEIL', 'FLOOR'];

class Parser {
  constructor(tokens) { this.tokens = tokens; this.i = 0; }
  get line() { return (this.tokens[this.i] || this.tokens[this.tokens.length - 1] || {line: 0}).line; }
  error(text) { throw new FileError(text, this.line); }
  peek(v, ahead = 0) { const t = this.tokens[this.i + ahead]; return !!t && (t.t === 'op' || t.t === 'id') && t.v === v; }
  is(type) { const t = this.tokens[this.i]; return !!t && t.t === type; }
  accept(v) { if (!this.peek(v)) return false; this.i++; return true; }
  expect(v) { if (!this.accept(v)) this.error(`'${v}' bekleniyordu`); }
  take(type, what) { if (!this.is(type)) this.error(`${what} bekleniyordu`); return this.tokens[this.i++].v; }
  name() { return this.take('id', 'isim'); }

  expression(level = 0) {
    if (level === PRECEDENCE.length) return this.unary();
    let a = this.expression(level + 1);
    while (this.is('op') && PRECEDENCE[level].includes(this.tokens[this.i].v)) {
      const op = this.tokens[this.i++].v;
      a = {k: 'binary', op, a, b: this.expression(level + 1), line: this.line};
    }
    return a;
  }
  unary() {
    for (const op of ['!', '~', '-']) if (this.accept(op)) return {k: 'unary', op, a: this.unary(), line: this.line};
    this.accept('+');
    return this.primary();
  }
  primary() {
    const line = this.line;
    if (this.accept('(')) { const e = this.expression(); this.expect(')'); return e; }
    if (this.is('num')) return {k: 'num', v: this.take('num'), line};
    if (this.is('bits')) return {k: 'bits', v: this.take('bits'), line};
    if (this.is('str')) return {k: 'str', v: this.take('str'), line};
    const name = this.name();
    if (FUNCTIONS.includes(name) && this.accept('(')) {
      const a = this.expression();
      this.expect(')');
      return {k: 'call', name, a, line};
    }
    return this.reference(name, line);
  }
  reference(name, line) {
    if (!this.accept('[')) return {k: 'var', name, line};
    if (this.accept(']')) return {k: 'whole', name, line};
    const high = this.expression();
    if (this.accept('..')) { const low = this.expression(); this.expect(']'); return {k: 'slice', name, high, low, line}; }
    this.expect(']');
    return {k: 'index', name, i: high, line};
  }
  state() {
    const s = STATES.indexOf(this.name());
    if (s < 0) this.error('JTAG durumu bekleniyordu');
    return s;
  }
  isState() { return this.is('id') && STATES.includes(this.tokens[this.i].v); }

  file() {
    const f = {notes: [], actions: [], blocks: new Map()};
    while (this.i < this.tokens.length) {
      const line = this.line, word = this.name();
      if (word === 'NOTE') { f.notes.push([this.take('str', 'metin'), this.take('str', 'metin')]); this.expect(';'); }
      else if (word === 'ACTION') f.actions.push(this.action());
      else if (word === 'DATA' || word === 'PROCEDURE') {
        const b = this.block(word === 'DATA', line);
        if (f.blocks.has(b.name)) throw new FileError(`${b.name} iki kez tanımlanmış`, line);
        f.blocks.set(b.name, b);
      } else if (word === 'CRC') break;
      else throw new FileError(`beklenmeyen '${word}'. Bu dosya JESD71 STAPL biçiminde olmayabilir`, line);
    }
    return f;
  }
  action() {
    const a = {name: this.name(), text: this.is('str') ? this.take('str') : '', procedures: []};
    this.expect('=');
    do {
      const name = this.name();
      const optional = this.accept('OPTIONAL');
      this.accept('RECOMMENDED');
      a.procedures.push({name, optional});
    } while (this.accept(','));
    this.expect(';');
    return a;
  }
  block(isData, line) {
    const b = {name: this.name(), isData, uses: [], body: [], line};
    if (this.accept('USES')) do b.uses.push(this.name()); while (this.accept(','));
    this.expect(';');
    const end = isData ? 'ENDDATA' : 'ENDPROC';
    while (!this.peek(end)) {
      if (this.i >= this.tokens.length) throw new FileError(`${b.name} kapanmamış`, line);
      if (this.accept(';')) continue;
      if (this.is('id') && this.peek(':', 1)) {
        b.body.push({s: 'label', name: this.name(), line: this.line});
        this.i++;
        continue;
      }
      b.body.push(this.statement());
    }
    this.i++;
    this.expect(';');
    return b;
  }
  statement() {
    const line = this.line, word = this.name();
    const done = s => { this.expect(';'); return {...s, line}; };
    const list = () => { const l = []; do l.push(this.expression()); while (this.accept(',')); return l; };
    switch (word) {
      case 'INTEGER':
      case 'BOOLEAN': {
        const s = {s: 'declare', bool: word === 'BOOLEAN', name: this.name()};
        if (this.accept('[')) { s.size = this.expression(); this.expect(']'); }
        if (this.accept('=')) s.init = list();
        return done(s);
      }
      case 'IF': {
        const test = this.expression();
        this.expect('THEN');
        return {s: 'if', test, then: this.statement(), line};
      }
      case 'FOR': {
        const s = {s: 'for', target: {k: 'var', name: this.name(), line}};
        this.expect('=');
        s.from = this.expression();
        this.expect('TO');
        s.to = this.expression();
        s.step = this.accept('STEP') ? this.expression() : {k: 'num', v: 1, line};
        return done(s);
      }
      case 'NEXT': return done({s: 'next', name: this.name()});
      case 'GOTO': return done({s: 'goto', name: this.name()});
      case 'CALL': return done({s: 'call', name: this.name()});
      case 'EXIT': return done({s: 'exit', code: this.expression()});
      case 'PUSH': return done({s: 'push', value: this.expression()});
      case 'POP': return done({s: 'pop', target: this.reference(this.name(), line)});
      case 'PRINT': return done({s: 'print', parts: list()});
      case 'EXPORT': { const key = this.take('str', 'metin'); this.expect(','); return done({s: 'export', key, parts: list()}); }
      case 'IRSTOP':
      case 'DRSTOP': {
        const state = this.state();
        if (!STABLE.includes(STATES[state])) this.error('burada bu JTAG durumu kullanılamaz');
        return done({s: 'stop', ir: word === 'IRSTOP', state});
      }
      case 'STATE': { const states = []; while (!this.peek(';')) { states.push(this.state()); this.accept(','); } return done({s: 'state', states}); }
      case 'WAIT':
      case 'TRST': return done(this.wait(word === 'WAIT' ? 'wait' : 'trst'));
      case 'FREQUENCY': { const s = {s: 'frequency', hz: this.peek(';') ? {k: 'num', v: 0, line} : this.expression()}; this.accept('HZ'); return done(s); }
      case 'PREIR': case 'POSTIR': case 'PREDR': case 'POSTDR': {
        const s = {s: 'padding', which: ['PREDR', 'POSTDR', 'PREIR', 'POSTIR'].indexOf(word), count: this.expression()};
        if (this.accept(',')) s.data = this.expression();
        return done(s);
      }
      case 'IRSCAN':
      case 'DRSCAN': return done(this.scan(word === 'IRSCAN'));
      case 'VECTOR': case 'VMAP':
        throw new FileError(`${word} desteklenmiyor: bu kart yalnızca JTAG pinlerini sürer`, line);
    }
    const target = this.reference(word, line);
    this.expect('=');
    return done({s: 'assign', target, value: this.expression()});
  }
  wait(s) { // [state,] [n CYCLES] [, n USEC] [, MAX n USEC] [, state]
    const w = {s, from: 1, to: 1, cycles: {k: 'num', v: 0}, us: {k: 'num', v: 0}};
    let first = true;
    while (!this.peek(';')) {
      if (this.isState()) {
        const state = this.state();
        if (!STABLE.includes(STATES[state])) this.error('burada bu JTAG durumu kullanılamaz');
        if (first) w.from = state; else w.to = state;
      } else {
        const max = this.accept('MAX'), e = this.expression();
        if (this.accept('CYCLES')) { if (!max) w.cycles = e; }
        else { this.expect('USEC'); if (!max) w.us = e; }
        first = false;
      }
      if (!this.accept(',')) break;
    }
    return w;
  }
  scan(ir) {
    const s = {s: 'scan', ir, bits: this.expression()};
    this.expect(',');
    s.tdi = this.expression();
    while (this.accept(',') || this.peek('CAPTURE') || this.peek('COMPARE')) {
      if (this.accept('CAPTURE')) s.capture = this.reference(this.name(), this.line);
      else {
        this.expect('COMPARE');
        s.expected = this.expression();
        this.expect(',');
        s.mask = this.expression();
        this.expect(',');
        s.result = this.reference(this.name(), this.line);
      }
    }
    return s;
  }
}

// --- STAPL: code -----------------------------------------------------------

// Keep in step with components/player/vm.c.
const OP = {};
'EXIT PUSH LOAD STORE LOAD_INDEX STORE_INDEX LOAD_BIT STORE_BIT ADD SUB MUL DIV MOD SHL SHR AND OR XOR NOT NEG LOGIC_NOT LOGIC_AND LOGIC_OR EQ NE LT GT LE GE ABS LOG2 SQRT CEIL_DIV CEIL_SQRT FLOOR_LOG2'
  .split(' ').forEach((n, i) => { OP[n] = i; });
'JUMP JUMP_ZERO CALL RETURN NEXT'.split(' ').forEach((n, i) => { OP[n] = 0x28 + i; });
'SLICE WHOLE TO_BITS TO_INT COPY CLEAR_BITS INIT_INTS CLEAR_INTS COPY_INTS'.split(' ').forEach((n, i) => { OP[n] = 0x30 + i; });
'SCAN END_STATE STATE WAIT FREQUENCY TRST PADDING'.split(' ').forEach((n, i) => { OP[n] = 0x40 + i; });
'PRINT_TEXT PRINT_INT PRINT_CHAR PRINT_BITS PROGRESS'.split(' ').forEach((n, i) => { OP[n] = 0x50 + i; });

const BINARY = {'+': 'ADD', '-': 'SUB', '*': 'MUL', '/': 'DIV', '%': 'MOD', '<<': 'SHL', '>>': 'SHR', '&': 'AND', '|': 'OR', '^': 'XOR',
  '&&': 'LOGIC_AND', '||': 'LOGIC_OR', '==': 'EQ', '!=': 'NE', '<': 'LT', '>': 'GT', '<=': 'LE', '>=': 'GE'};
const CONSTANT = 0x80000000;

// These destroy keys, and one of them the device.
const isForbidden = name => name.includes('ZEROIZE');

class Compiler {
  constructor(file) {
    this.file = file;
    this.code = new Bytes();
    this.pool = new Bytes(); // Constant bits and texts
    this.known = new Map();
    this.ramBits = 0;
    this.intVars = 0;
    this.fixups = [];
    this.entry = new Map();
  }

  // Pass 1: which procedures are needed, and what each name means.
  resolve(name, path) {
    const b = this.file.blocks.get(name);
    if (!b) throw new FileError(`${name} tanımlı değil`);
    if (path.includes(name)) throw new FileError(`${name} kendini çağırıyor, bu desteklenmiyor`, b.line);
    if (b.symbols) return;
    b.symbols = new Map();
    for (const u of b.uses) {
      const other = this.file.blocks.get(u);
      if (!other) throw new FileError(`${b.name}: ${u} tanımlı değil`, b.line);
      if (!other.isData) continue;
      this.resolve(u, [...path, name]);
      for (const [k, v] of other.symbols) b.symbols.set(k, v);
    }
    const loops = [];
    for (const s of b.body) this.bind(b, s, loops, [...path, name]);
    if (loops.length) throw new FileError('NEXT eksik', loops[0].line);
  }

  bind(b, s, loops, path) {
    const refs = e => {
      if (!e || typeof e !== 'object') return;
      if (Array.isArray(e)) return e.forEach(refs);
      if (e.name !== undefined && ['var', 'whole', 'slice', 'index'].includes(e.k)) {
        e.symbol = b.symbols.get(e.name);
        if (!e.symbol) throw new FileError(`${e.name} tanımlı değil`, e.line);
      }
      refs(e.a); refs(e.b); refs(e.i); refs(e.high); refs(e.low);
    };
    const write = e => { refs(e); e.symbol.written = true; };
    switch (s.s) {
      case 'declare': {
        refs(s.init); refs(s.size);
        const size = s.size && this.constant(s.size);
        if (s.size && !(size > 0 && size <= 0x7fffffff)) throw new FileError('dizi boyutu sabit ve pozitif olmalı', s.line);
        const old = b.symbols.get(s.name);
        if (old && old.owner === b && old.bool === s.bool && old.size === size) s.symbol = old;
        else s.symbol = {name: s.name, owner: b, bool: s.bool, size};
        s.symbol.declarations = (s.symbol.declarations || 0) + 1;
        b.symbols.set(s.name, s.symbol);
        break;
      }
      case 'for':
        refs([s.from, s.to, s.step]);
        if (!b.symbols.has(s.target.name)) b.symbols.set(s.target.name, {name: s.target.name, owner: b, bool: false});
        write(s.target);
        loops.push(s);
        break;
      case 'next':
        s.loop = loops.pop();
        if (!s.loop || s.loop.target.name !== s.name) throw new FileError(`NEXT ${s.name} için FOR yok`, s.line);
        break;
      case 'call': {
        const p = this.file.blocks.get(s.name);
        if (!p || p.isData) throw new FileError(`${s.name} yordamı yok`, s.line);
        this.resolve(s.name, path);
        break;
      }
      case 'if': refs(s.test); this.bind(b, s.then, loops, path); break;
      case 'assign': refs(s.value); write(s.target); break;
      case 'pop': write(s.target); break;
      case 'scan':
        refs([s.bits, s.tdi, s.expected, s.mask]);
        if (s.capture) write(s.capture);
        if (s.result) write(s.result);
        break;
      default: refs([s.code, s.value, s.parts, s.cycles, s.us, s.hz, s.count, s.data]);
    }
  }

  constant(e) { // Value of a constant expression, or undefined
    if (e.k === 'num') return e.v;
    if (e.k === 'unary' && e.op === '-') { const a = this.constant(e.a); return a === undefined ? a : -a | 0; }
    if (e.k !== 'binary') return undefined;
    const a = this.constant(e.a), b = this.constant(e.b);
    if (a === undefined || b === undefined) return undefined;
    return {'+': a + b, '-': a - b, '*': Math.imul(a, b), '/': b ? Math.trunc(a / b) : undefined}[e.op];
  }

  // Pass 2: memory and code.
  op(name, ...numbers) { this.code.byte(OP[name]); for (const n of numbers) this.code.number(n); }
  push(v) { this.code.byte(OP.PUSH); this.code.number(v << 1 ^ v >> 31); }
  jump(name, label) { // Five bytes, filled in later
    this.code.byte(OP[name]);
    this.target(label);
  }
  target(label) {
    this.fixups.push([this.code.length, label]);
    for (let i = 0; i < 5; i++) this.code.byte(0);
  }
  here(label) { label.at = this.code.length; }

  stored(data) { // Byte offset in the pool. Short constants are shared.
    const key = data.length <= 64 ? String.fromCharCode(...data) : null;
    if (key !== null && this.known.has(key)) return this.known.get(key);
    const at = this.pool.length;
    this.pool.data(data);
    if (key !== null) this.known.set(key, at);
    return at;
  }
  constantBits(b) { return [(CONSTANT | this.stored(b.data) * 8) >>> 0, b.bits]; }

  place(sym) {
    if (sym.at !== undefined) return sym.at;
    if (sym.bool && sym.size) {
      sym.at = this.ramBits;
      this.ramBits += sym.size + 7 & ~7;
    } else {
      sym.at = this.intVars;
      this.intVars += sym.size || 1;
    }
    return sym.at;
  }

  isBits(e) {
    if (e.k === 'bits' || (e.k === 'call' && e.name === 'BOOL')) return true;
    return ['var', 'whole', 'slice'].includes(e.k) && e.symbol.bool && !!e.symbol.size;
  }

  int(e) { // Leaves one integer on the stack
    if (this.isBits(e) && e.k !== 'call') { this.slice(e); return this.op('TO_INT'); }
    switch (e.k) {
      case 'num': return this.push(e.v);
      case 'var':
        if (e.symbol.size) break;
        return this.op('LOAD', this.place(e.symbol));
      case 'index':
        if (!e.symbol.size) throw new FileError(`${e.name} bir dizi değil`, e.line);
        this.int(e.i);
        return this.op(e.symbol.bool ? 'LOAD_BIT' : 'LOAD_INDEX', this.place(e.symbol), e.symbol.size);
      case 'unary': this.int(e.a); return this.op({'!': 'LOGIC_NOT', '~': 'NOT', '-': 'NEG'}[e.op]);
      case 'binary': this.int(e.a); this.int(e.b); return this.op(BINARY[e.op]);
      case 'call':
        if (e.name === 'INT') { this.slice(e.a); return this.op('TO_INT'); }
        // CEIL and FLOOR change how the operation inside them rounds.
        if (e.name === 'CEIL' && e.a.k === 'binary' && e.a.op === '/') { this.int(e.a.a); this.int(e.a.b); return this.op('CEIL_DIV'); }
        if (e.name === 'CEIL' && e.a.k === 'call' && e.a.name === 'SQRT') { this.int(e.a.a); return this.op('CEIL_SQRT'); }
        if (e.name === 'FLOOR' && e.a.k === 'call' && e.a.name === 'LOG2') { this.int(e.a.a); return this.op('FLOOR_LOG2'); }
        this.int(e.a);
        if (['ABS', 'LOG2', 'SQRT'].includes(e.name)) this.op(e.name);
        return;
    }
    throw new FileError('burada bir sayı bekleniyordu', e.line);
  }

  slice(e) { // Leaves address and length of a bit string
    if (e.k === 'bits') return this.op('WHOLE', ...this.constantBits(e.v));
    if (!this.isBits(e) || e.k === 'call') { // A number or a single Boolean
      this.int(e.k === 'call' && e.name === 'BOOL' ? e.a : e);
      return this.op('TO_BITS');
    }
    const at = this.place(e.symbol) >>> 0;
    if (e.k !== 'slice') return this.op('WHOLE', at, e.symbol.size);
    this.int(e.high);
    this.int(e.low);
    this.op('SLICE', at, e.symbol.size);
  }

  // value: leaves the new value on the stack.
  store(target, value) {
    const sym = target.symbol, at = this.place(sym);
    if (target.k === 'index') {
      if (!sym.size) throw new FileError(`${target.name} bir dizi değil`, target.line);
      this.int(target.i);
      value();
      return this.op(sym.bool ? 'STORE_BIT' : 'STORE_INDEX', at, sym.size);
    }
    if (target.k !== 'var' || sym.size) throw new FileError('diziye tek değer atanamaz', target.line);
    value();
    if (sym.bool) { this.op('LOGIC_NOT'); this.op('LOGIC_NOT'); }
    this.op('STORE', at);
  }

  assign(target, value) {
    if (this.isBits(target)) { this.slice(target); this.slice(value); return this.op('COPY'); }
    if (target.symbol.size && target.k !== 'index') { // Integer array
      const range = e => {
        if (!['var', 'whole', 'slice'].includes(e.k) || !e.symbol.size || e.symbol.bool) throw new FileError('tamsayı dizisi bekleniyordu', e.line);
        if (e.k === 'slice') { this.int(e.high); this.int(e.low); } else { this.push(e.symbol.size - 1); this.push(0); }
      };
      range(target);
      range(value);
      return this.op('COPY_INTS', this.place(target.symbol), target.symbol.size, this.place(value.symbol), value.symbol.size);
    }
    this.store(target, () => this.int(value));
  }

  declare(s) {
    const sym = s.symbol;
    if (sym.bool && sym.size) {
      if (s.init && s.init.length !== 1) throw new FileError('dizi verisi hatalı', s.line);
      const init = s.init && s.init[0];
      if (init && init.k === 'bits' && !sym.written && sym.declarations === 1) {
        // Never changed: stays in flash. This is where the bitstream goes.
        const b = init.v.bits >= sym.size ? init.v : resize(init.v, sym.size);
        sym.at = this.constantBits(b)[0];
        return;
      }
      const at = this.place(sym);
      this.op('CLEAR_BITS', at, sym.size);
      if (init) { this.op('WHOLE', at, sym.size); this.slice(init); this.op('COPY'); }
    } else if (sym.size) {
      const at = this.place(sym);
      if (!s.init) return this.op('CLEAR_INTS', at, sym.size);
      if (s.init.length !== sym.size) throw new FileError(`${sym.name}: ${sym.size} değer bekleniyordu, ${s.init.length} var`, s.line);
      const values = s.init.map(e => this.constant(e));
      if (values.includes(undefined)) throw new FileError('dizi değerleri sabit olmalı', s.line);
      // The first value belongs to the highest index.
      const data = new DataView(new ArrayBuffer(4 * sym.size));
      values.forEach((v, i) => data.setInt32(4 * (sym.size - 1 - i), v, true));
      this.op('INIT_INTS', at, sym.size, this.stored(new Uint8Array(data.buffer)));
    } else {
      this.store({k: 'var', name: sym.name, symbol: sym, line: s.line}, () => s.init ? this.int(s.init[0]) : this.push(0));
    }
  }

  text(t) {
    const data = new TextEncoder().encode(t);
    if (data.length) this.op('PRINT_TEXT', this.stored(data), data.length);
  }
  print(parts) {
    for (const p of parts) {
      if (p.k === 'str') this.text(p.v);
      else if (p.k === 'call' && p.name === 'CHR$') { this.int(p.a); this.op('PRINT_CHAR'); }
      else if (this.isBits(p)) { this.slice(p); this.op('PRINT_BITS'); }
      else { this.int(p); this.op('PRINT_INT'); }
    }
    this.text('\n');
  }

  statement(s, labels) {
    const label = name => {
      if (!labels.has(name)) labels.set(name, {name, line: s.line});
      return labels.get(name);
    };
    switch (s.s) {
      case 'declare': return this.declare(s);
      case 'label':
        if (label(s.name).at !== undefined) throw new FileError(`${s.name} etiketi iki kez var`, s.line);
        return this.here(label(s.name));
      case 'goto': return this.jump('JUMP', label(s.name));
      case 'if': {
        const end = {};
        this.int(s.test);
        this.jump('JUMP_ZERO', end);
        this.statement(s.then, labels);
        return this.here(end);
      }
      case 'for':
        s.limit = this.intVars++;
        s.stepAt = this.intVars++;
        s.start = {};
        this.assign(s.target, s.from);
        this.int(s.to);
        this.op('STORE', s.limit);
        this.int(s.step);
        this.op('STORE', s.stepAt);
        return this.here(s.start);
      case 'next':
        this.op('NEXT', this.place(s.loop.target.symbol), s.loop.limit, s.loop.stepAt);
        return this.target(s.loop.start);
      case 'call': return this.jump('CALL', this.procedure(s.name));
      case 'exit': this.int(s.code); return this.op('EXIT');
      case 'push': return this.int(s.value);
      case 'pop': { // The value is below the index that an array would push
        const temporary = this.intVars++;
        this.op('STORE', temporary);
        return this.store(s.target, () => this.op('LOAD', temporary));
      }
      case 'assign': return this.assign(s.target, s.value);
      case 'print': return this.print(s.parts);
      case 'export':
        if (s.key === 'PERCENT_DONE' && s.parts.length === 1) { this.int(s.parts[0]); return this.op('PROGRESS'); }
        this.text(`${s.key} = `);
        return this.print(s.parts);
      case 'stop': this.op('END_STATE'); this.code.byte(s.ir ? 1 : 0); return this.code.byte(s.state);
      case 'state': for (const x of s.states) { this.op('STATE'); this.code.byte(x); } return;
      case 'wait': this.int(s.cycles); this.int(s.us); this.op('WAIT'); this.code.byte(s.from); return this.code.byte(s.to);
      case 'trst': this.int(s.cycles); this.int(s.us); return this.op('TRST');
      case 'frequency': this.int(s.hz); return this.op('FREQUENCY');
      case 'padding':
        this.int(s.count);
        if (s.data) this.slice(s.data);
        this.op('PADDING');
        return this.code.byte(s.which | (s.data ? 0 : 4));
      case 'scan': {
        this.int(s.bits);
        this.slice(s.tdi);
        if (s.capture) {
          if (this.isBits(s.capture)) this.slice(s.capture);
          else if (s.capture.k === 'index' && s.capture.symbol.bool) this.slice({...s.capture, k: 'slice', high: s.capture.i, low: s.capture.i});
          else throw new FileError('CAPTURE için BOOLEAN dizisi gerekir', s.line);
        }
        if (s.expected) { this.slice(s.expected); this.slice(s.mask); }
        this.op('SCAN');
        this.code.byte((s.ir ? 1 : 0) | (s.capture ? 2 : 0) | (s.expected ? 4 : 0));
        if (!s.expected) return;
        if (s.result.k === 'var') return this.op('STORE', this.place(s.result.symbol));
        const temporary = this.intVars++;
        this.op('STORE', temporary);
        return this.store(s.result, () => this.op('LOAD', temporary));
      }
    }
    throw new FileError(`bilinmeyen komut ${s.s}`, s.line);
  }

  procedure(name) {
    if (!this.entry.has(name)) { this.entry.set(name, {name}); this.pending.push(name); }
    return this.entry.get(name);
  }

  block(name) {
    const b = this.file.blocks.get(name), labels = new Map();
    this.here(this.entry.get(name));
    for (const s of b.body) this.statement(s, labels);
    this.op('RETURN');
    for (const l of labels.values()) if (l.at === undefined) throw new FileError(`${l.name} etiketi yok`, l.line);
  }

  compile() {
    const actions = this.file.actions.filter(a => !isForbidden(a.name) && !a.procedures.some(p => isForbidden(p.name)));
    if (!actions.length) throw new FileError('dosyada çalıştırılabilir işlem (ACTION) yok');
    if (actions.length > 32) throw new FileError('dosyada çok fazla işlem var');
    this.pending = [];
    const data = new Set();
    for (const a of actions) for (const p of a.procedures) if (!p.optional) this.resolve(p.name, []);
    for (const b of this.file.blocks.values()) if (b.isData && b.symbols) data.add(b);

    // Data blocks first: this decides which arrays stay in flash.
    const init = {};
    this.here(init);
    for (const b of data) for (const s of b.body) this.statement(s, new Map());
    this.op('RETURN');
    const entries = actions.map(a => {
      const at = this.code.length;
      this.jump('CALL', init);
      for (const p of a.procedures) if (!p.optional) this.jump('CALL', this.procedure(p.name));
      this.push(0);
      this.op('EXIT');
      return at;
    });
    while (this.pending.length) this.block(this.pending.pop());

    const code = this.code.result();
    for (const [at, label] of this.fixups) {
      let v = label.at;
      for (let i = 0; i < 5; i++, v >>>= 7) code[at + i] = v & 127 | (i < 4 ? 128 : 0);
    }
    const note = k => (this.file.notes.find(n => n[0].toUpperCase() === k) || [])[1] || '';
    const info = {kind: 'stapl', actions: actions.map(a => ({name: a.name, text: a.text})),
      skipped: this.file.actions.length - actions.length,
      device: note('DEVICE'), design: note('DESIGN'), date: note('DATE'), idcode: note('IDCODE'), creator: note('CREATOR')};
    return {info, actions: entries, code, data: this.pool.result(), ramBits: this.ramBits, intVars: this.intVars};
  }
}

function compileStapl(src, name) {
  const crc = staplCrcOk(src);
  if (crc === false) throw new FileError('dosya bozuk: CRC uyuşmuyor');
  const c = new Compiler(new Parser(lex(src)).file()).compile();
  c.info.name = name;
  c.info.crc = crc === true;
  return {info: c.info, data: program(KIND_STAPL, c.code, c.data, c.info, c.actions, {ramBits: c.ramBits, intVars: c.intVars})};
}

// --- SVF -------------------------------------------------------------------

const SVF = {END: 0, SCAN: 1, END_STATE: 2, STATE: 3, RUN: 4, FREQUENCY: 5, TRST: 6, PROGRESS: 7};
const SCAN = {IR: 1, TDO: 2, TDO_SAME: 4, MASK: 8, MASK_SAME: 16, FIRST: 32, LAST: 64};
const SEGMENT_BYTES = 4096; // Longest piece of a scan; the board buffers it.

class SvfCompiler {
  constructor() {
    this.out = new Bytes();
    this.line = 1;     // While reading
    this.lastLine = 1; // Of the last scan, as the board counts
    this.statement = new Uint8Array(4096);
    this.length = 0;
    this.comment = false;
    this.slash = false;
    this.pads = {HIR: zeros(0), TIR: zeros(0), HDR: zeros(0), TDR: zeros(0)};
    this.padInfo = {};
    this.sticky = {SIR: {}, SDR: {}, HIR: {}, TIR: {}, HDR: {}, TDR: {}};
    this.run = 1;
    this.runEnd = 1;
    this.scans = 0;
    this.sentTdo = null;
    this.sentMask = null;
  }

  // Feed the file piece by piece; take the output with take().
  feed(chunk) {
    for (let i = 0; i < chunk.length; i++) {
      const c = chunk[i];
      if (c === 10) this.line++;
      if (this.comment) { if (c === 10 || c === 13) this.comment = false; continue; }
      if (c === 33 || (c === 47 && this.slash)) { // ! or //
        if (c === 47) this.length--;
        this.comment = true;
        this.slash = false;
        continue;
      }
      this.slash = c === 47;
      if (c === 59) { this.finish(); continue; }
      if (this.length === 0) { if (isSpace(c)) continue; this.start = this.line; }
      if (this.length === this.statement.length) {
        const next = new Uint8Array(this.length * 2);
        next.set(this.statement);
        this.statement = next;
      }
      this.statement[this.length++] = c;
    }
  }
  end() {
    if (this.length) throw new FileError('son komut eksik (; yok)', this.start);
    if (!this.scans) throw new FileError('dosyada SIR veya SDR komutu yok');
    this.out.byte(SVF.PROGRESS); this.out.byte(100);
    this.out.byte(SVF.END);
  }
  take() { const r = this.out.result().slice(); this.out.length = 0; return r; }
  progress(percent) { this.out.byte(SVF.PROGRESS); this.out.byte(percent); }

  finish() {
    const s = this.statement.subarray(0, this.length);
    this.length = 0;
    if (!s.length) return;
    // Words, and byte ranges in parentheses
    const words = [];
    for (let i = 0; i < s.length;) {
      if (isSpace(s[i])) { i++; continue; }
      const from = i;
      if (s[i] === 40) {
        const to = s.indexOf(41, i);
        if (to < 0) throw new FileError("')' eksik", this.start);
        words.push([from + 1, to]);
        i = to + 1;
      } else {
        while (i < s.length && !isSpace(s[i]) && s[i] !== 40) i++;
        words.push(String.fromCharCode(...s.subarray(from, i)).toUpperCase());
      }
    }
    this.command(s, words);
  }

  state(name, stable) {
    const i = STATES.indexOf(name);
    if (i < 0 || (stable && !STABLE.includes(name))) throw new FileError(`geçersiz JTAG durumu ${name}`, this.start);
    return i;
  }

  number(text) {
    const n = Number(text);
    if (text === undefined || !(n >= 0)) throw new FileError(`sayı bekleniyordu: ${text}`, this.start);
    return n;
  }

  // TDI, MASK and SMASK stay valid until the length changes; TDO does not.
  scanArguments(s, w) {
    const bits = this.number(w[1]), keep = this.sticky[w[0]];
    if (!Number.isInteger(bits)) throw new FileError('geçersiz uzunluk', this.start);
    if (keep.bits !== bits) { keep.bits = bits; keep.TDI = keep.MASK = null; }
    let tdo = null;
    for (let i = 2; i < w.length; i += 2) {
      if (!['TDI', 'TDO', 'MASK', 'SMASK'].includes(w[i]) || !Array.isArray(w[i + 1])) throw new FileError(`beklenmeyen '${w[i]}'`, this.start);
      const v = resize(parseHex(s, w[i + 1][0], w[i + 1][1], this.start), bits);
      if (w[i] === 'TDO') tdo = v; else keep[w[i]] = v;
    }
    if (bits > 0 && !keep.TDI) throw new FileError('TDI eksik', this.start);
    return {bits, tdi: keep.TDI || zeros(0), tdo, mask: tdo ? keep.MASK || ones(bits) : zeros(bits)};
  }

  command(s, w) {
    const out = this.out;
    switch (w[0]) {
      case 'SIR':
      case 'SDR': {
        const a = this.scanArguments(s, w), ir = w[0] === 'SIR';
        if (a.bits > 0) this.scan(ir, [this.padInfo[ir ? 'HIR' : 'HDR'], a, this.padInfo[ir ? 'TIR' : 'TDR']].filter(Boolean));
        return;
      }
      case 'HIR': case 'TIR': case 'HDR': case 'TDR':
        this.padInfo[w[0]] = this.scanArguments(s, w);
        return;
      case 'ENDIR':
      case 'ENDDR': out.byte(SVF.END_STATE); out.byte(w[0] === 'ENDIR' ? 1 : 0); out.byte(this.state(w[1], true)); return;
      case 'STATE': for (const x of w.slice(1)) { out.byte(SVF.STATE); out.byte(this.state(x, false)); } return;
      case 'FREQUENCY': out.byte(SVF.FREQUENCY); out.number(w.length > 1 ? Math.max(1, Math.floor(this.number(w[1]) / 1000)) : 0); return;
      case 'TRST':
        if (!['ON', 'OFF', 'Z', 'ABSENT'].includes(w[1])) throw new FileError('TRST ON, OFF, Z veya ABSENT olmalı', this.start);
        out.byte(SVF.TRST); out.byte(w[1] === 'ON' ? 0 : 1);
        return;
      case 'RUNTEST': return this.runTest(w);
      case 'PIO': case 'PIOMAP': throw new FileError(`${w[0]} desteklenmiyor: bu kart yalnızca JTAG pinlerini sürer`, this.start);
    }
    throw new FileError(`bilinmeyen komut '${w[0]}'. Bu dosya SVF olmayabilir`, this.start);
  }

  runTest(w) { // [state] [n TCK|SCK] [t SEC [MAXIMUM t SEC]] [ENDSTATE state]
    let i = 1, cycles = 0, us = 0;
    if (STATES.includes(w[i])) this.run = this.runEnd = this.state(w[i++], true);
    while (i < w.length) {
      if (w[i] === 'ENDSTATE') { this.runEnd = this.state(w[i + 1], true); i += 2; }
      else if (w[i] === 'MAXIMUM') { this.number(w[i + 1]); i += 3; }
      else {
        const n = this.number(w[i]), unit = w[i + 1];
        if (unit === 'TCK' || unit === 'SCK') cycles = Math.ceil(n);
        else if (unit === 'SEC') us = Math.ceil(n * 1e6 - 1e-6);
        else throw new FileError(`TCK, SCK veya SEC bekleniyordu: ${unit}`, this.start);
        i += 2;
      }
    }
    if (cycles > 0xffffffff || us > 0xffffffff) throw new FileError('bekleme çok uzun', this.start);
    this.out.byte(SVF.RUN); this.out.byte(this.run); this.out.byte(this.runEnd);
    this.out.number(cycles); this.out.number(us);
  }

  // sent(share) is called after every segment.
  scan(ir, parts, sent) {
    const tdi = join(parts.map(p => ({bits: p.bits, data: p.tdi.data})));
    const compare = parts.some(p => p.tdo);
    const tdo = compare && join(parts.map(p => p.tdo || zeros(p.bits)));
    const mask = compare && join(parts.map(p => p.mask));
    this.scans++;
    for (let at = 0; at < tdi.data.length; at += SEGMENT_BYTES) {
      const end = Math.min(at + SEGMENT_BYTES, tdi.data.length), whole = at === 0 && end === tdi.data.length;
      const bits = Math.min(tdi.bits, end * 8) - at * 8;
      let flags = (ir ? SCAN.IR : 0) | (at === 0 ? SCAN.FIRST : 0) | (end === tdi.data.length ? SCAN.LAST : 0);
      let t = null, m = null;
      if (compare) {
        t = tdo.data.subarray(at, end);
        m = mask.data.subarray(at, end);
        const full = ones(bits).data;
        if (whole && this.sentTdo && equal(t, this.sentTdo)) flags |= SCAN.TDO_SAME;
        else flags |= SCAN.TDO;
        if (equal(m, full)) this.sentMask = null;
        else if (whole && this.sentMask && equal(m, this.sentMask)) flags |= SCAN.MASK_SAME;
        else { flags |= SCAN.MASK; this.sentMask = whole ? m.slice() : null; }
        this.sentTdo = whole ? t.slice() : null;
      }
      this.out.byte(SVF.SCAN);
      this.out.byte(flags);
      this.out.number(bits);
      this.out.number(this.start - this.lastLine);
      this.lastLine = this.start;
      this.out.data(tdi.data.subarray(at, end));
      if (flags & SCAN.TDO) this.out.data(t);
      if (flags & SCAN.MASK) this.out.data(m);
      if (sent) sent(end / tdi.data.length);
    }
  }
}

function svfHeader() { return header(KIND_SVF, {scanBytes: SEGMENT_BYTES}); }

// chunks: async iterable of Uint8Array. Yields pieces of the operation list.
async function* svfOperations(chunks, size) {
  const c = new SvfCompiler();
  let read = 0, percent = 0;
  for await (const chunk of chunks) {
    for (let i = 0; i < chunk.length; i += 65536) {
      const part = chunk.subarray(i, i + 65536);
      c.feed(part);
      read += part.length;
      const p = Math.min(99, Math.floor(read * 100 / size));
      if (p !== percent) c.progress(percent = p);
      if (c.out.length >= 16384) yield c.take();
    }
  }
  c.end();
  yield c.take();
}

// null if the result is larger than limit: then the file must be streamed.
async function compileSvf(chunks, size, name, limit) {
  const parts = [];
  let total = 0;
  for await (const p of svfOperations(chunks, size)) {
    parts.push(p);
    total += p.length;
    if (total > limit - 1024) return null;
  }
  const code = new Uint8Array(total);
  let at = 0;
  for (const p of parts) { code.set(p, at); at += p.length; }
  return svfProgram(code, {name});
}

function svfProgram(code, about) {
  const info = {kind: 'svf', ...about, actions: [{name: 'PLAY', text: ''}]};
  return {info, data: program(KIND_SVF, code, new Uint8Array(0), info, [], {scanBytes: SEGMENT_BYTES})};
}

// --- Xilinx .bit files ------------------------------------------------------
// Become the same operations as an SVF file: the JTAG configuration sequence of
// UG470 (7 series) and UG570 (UltraScale). For one FPGA alone in the chain,
// with an instruction register of 6 bits.

// IDCODE without the revision
const XILINX = {
  0x3622093: 'XC7S6', 0x3620093: 'XC7S15', 0x37C4093: 'XC7S25', 0x362F093: 'XC7S50', 0x37C8093: 'XC7S75', 0x37C7093: 'XC7S100',
  0x37C3093: 'XC7A12T', 0x362E093: 'XC7A15T', 0x37C2093: 'XC7A25T', 0x362D093: 'XC7A35T', 0x362C093: 'XC7A50T', 0x3632093: 'XC7A75T',
  0x3631093: 'XC7A100T', 0x3636093: 'XC7A200T', 0x3647093: 'XC7K70T', 0x364C093: 'XC7K160T', 0x3651093: 'XC7K325T', 0x3747093: 'XC7K355T',
  0x3656093: 'XC7K410T', 0x3752093: 'XC7K420T', 0x3751093: 'XC7K480T', 0x3671093: 'XC7V585T', 0x3667093: 'XC7VX330T', 0x3682093: 'XC7VX415T',
  0x3687093: 'XC7VX485T', 0x3692093: 'XC7VX550T', 0x3691093: 'XC7VX690T', 0x3696093: 'XC7VX980T',
  0x3824093: 'XCKU025', 0x3823093: 'XCKU035', 0x3822093: 'XCKU040', 0x3919093: 'XCKU060', 0x3844093: 'XCKU095',
  0x4A63093: 'XCKU3P', 0x4A62093: 'XCKU5P', 0x484A093: 'XCKU9P', 0x4A4E093: 'XCKU11P', 0x4A52093: 'XCKU13P', 0x4A56093: 'XCKU15P',
  0x3939093: 'XCVU065', 0x3843093: 'XCVU080', 0x3842093: 'XCVU095', 0x4B39093: 'XCVU3P',
};
// The page explains a failure by the "line" where the player stopped.
const BIT_STEP = {IDCODE: 1, INIT: 2, DATA: 3, CRC: 4, DONE: 5};

// The first value that a bitstream writes to a configuration register, looking
// only in front of the frame data. 0 if there is none.
function bitRegister(data, register) {
  const words = new DataView(data.buffer, data.byteOffset, data.length), end = Math.min(data.length - 8, 8192);
  let sync = 0;
  while (sync < end && words.getUint32(sync) !== 0xAA995566) sync++;
  for (let i = sync + 4; i < end && words.getUint32(i) !== 0x30004000; i += 4)
    if (words.getUint32(i) === (0x30000001 | register << 13) >>> 0) return words.getUint32(i + 4);
  return 0;
}

function parseBit(src) {
  const wrong = () => new FileError('bu bir Xilinx .bit dosyası değil');
  if (src.length < 64 || src[0] !== 0 || src[1] !== 9 || src[13] !== 0x61) throw wrong();
  const fields = {}, view = new DataView(src.buffer, src.byteOffset, src.length);
  let at = 13;
  for (const tag of 'abcd') {
    if (at + 3 > src.length || src[at] !== tag.charCodeAt(0)) throw wrong();
    const length = view.getUint16(at + 1);
    if (at + 3 + length > src.length) throw wrong();
    fields[tag] = new TextDecoder('latin1').decode(src.subarray(at + 3, at + 3 + length)).replace(/\0.*$/s, '');
    at += 3 + length;
  }
  if (at + 5 > src.length || src[at] !== 0x65) throw wrong();
  const length = view.getUint32(at + 1), data = src.subarray(at + 5, at + 5 + length);
  if (data.length !== length || length === 0) throw new FileError('.bit dosyası yarım');
  if (/PARTIAL=TRUE/i.test(fields.a)) throw new FileError('bu kısmi (partial) bir bitstream, tek başına yüklenemez');

  let idcode = bitRegister(data, 12) & 0x0fffffff;   // The bitstream itself checks it.
  const part = fields.b.toLowerCase().replace(/^xc/, '');
  if (!idcode) // Encrypted: by the name.
    for (const id in XILINX) if (part.startsWith(XILINX[id].slice(2).toLowerCase())) idcode = Number(id);
  if (!XILINX[idcode]) throw new FileError(`${fields.b} sayfadan yüklenemiyor. OpenOCD ile dene (host/xilinx.cfg)`);
  return {data, idcode, chip: XILINX[idcode], design: fields.a.split(';')[0], date: `${fields.c} ${fields.d}`.trim()};
}

function compileBit(src, name) {
  const b = parseBit(src);
  return svfProgram(bitOperations(b), aboutBit(b, name));
}

function aboutBit(b, name) {
  return {name, format: 'BIT', device: b.chip, design: b.design, date: b.date, idcode: b.idcode.toString(16).toUpperCase().padStart(8, '0')};
}

function bitOperations(b) {
  const c = new SvfCompiler(), IDLE = 1, reverse = new Uint8Array(256);
  for (let i = 0; i < 256; i++) for (let k = 0; k < 8; k++) if (i >> k & 1) reverse[i] |= 128 >> k;
  // Configuration data goes most significant bit first.
  const config = bytes => ({bits: bytes.length * 8, data: Uint8Array.from(bytes, x => reverse[x])});
  const words = (...w) => config(w.flatMap(x => [x >>> 24, x >>> 16 & 255, x >>> 8 & 255, x & 255]));
  const number = (bits, v) => ({bits, data: Uint8Array.from({length: Math.ceil(bits / 8)}, (_, i) => v >>> 8 * i & 255)});
  const scan = (ir, tdi, tdo, mask, sent) => c.scan(ir, [{bits: tdi.bits, tdi, tdo, mask: mask || zeros(tdi.bits)}], sent);
  const instruction = (v, tdo, mask) => scan(true, number(6, v), tdo === undefined ? null : number(6, tdo), mask === undefined ? null : number(6, mask));
  const step = n => { c.start = BIT_STEP[n]; };
  const reset = () => { c.out.byte(SVF.STATE); c.out.byte(0); };
  const run = (cycles, us) => { c.out.byte(SVF.RUN); c.out.byte(IDLE); c.out.byte(IDLE); c.out.number(cycles); c.out.number(us); };

  step('IDCODE');
  reset();
  instruction(0x09);
  scan(false, number(32, 0), number(32, b.idcode), number(32, 0x0fffffff));
  step('INIT');
  instruction(0x0B);                    // JPROGRAM: clears the FPGA.
  instruction(0x14);
  run(10000, 100000);
  instruction(0x14, 0x10, 0x30);        // INIT_COMPLETE, not DONE
  step('DATA');
  instruction(0x05);                    // CFG_IN
  let percent = 0;
  scan(false, config(b.data), null, null, share => { const p = Math.floor(share * 98); if (p !== percent) c.progress(percent = p); });
  instruction(0x0C);                    // JSTART
  run(2000, 100000);
  step('CRC');
  reset();
  instruction(0x05);                    // Reads the status register
  scan(false, words(0xffffffff, 0xAA995566, 0x20000000, 0x2800E001, 0x20000000, 0x20000000));
  instruction(0x04);                    // CFG_OUT
  scan(false, number(32, 0), number(32, 0), number(32, 0x80000000));   // Bit 0, which comes last: CRC error
  instruction(0x05);
  scan(false, words(0x30008001, 0x0000000D, 0x20000000, 0x20000000));  // DESYNC
  step('DONE');
  instruction(0x3F, 0x20, 0x20);
  reset();
  c.end();
  return c.take();
}

// For the flash beside the FPGA: a .bit file as it is, or an .mcs file.
// getBridge(name) resolves to the .bit file that connects the flash to JTAG.
const BRIDGES = ['XC7S25', 'XC7S50', 'XC7A12T', 'XC7A15T', 'XC7A25T', 'XC7A35T', 'XC7A50T', 'XC7A75T', 'XC7A100T', 'XC7A200T', 'XC7K70T', 'XC7K160T', 'XC7K325T'];

async function compileFlash(src, name, getBridge) {
  let b;
  if (/\.mcs$/i.test(name)) {
    const parts = parseIntelHex(src), end = parts.reduce((n, p) => Math.max(n, p.address + p.data.length), 0);
    if (end > 1 << 24) throw new FileError('MCS dosyası 16 MB\'tan büyük');
    const data = new Uint8Array(end).fill(0xff);
    for (const p of parts) data.set(p.data, p.address);
    const idcode = bitRegister(data, 12) & 0x0fffffff;
    if (!XILINX[idcode]) throw new FileError('MCS dosyasında Xilinx tasarımı bulunamadı');
    b = {data, idcode, chip: XILINX[idcode], design: '', date: ''};
  } else {
    b = parseBit(src);
  }
  if (!BRIDGES.includes(b.chip)) throw new FileError(`${b.chip} için kalıcı yazma sayfadan yapılamıyor. OpenOCD ile dene (host/xilinx.cfg)`);
  const bridge = parseBit(await getBridge(b.chip.toLowerCase()));
  if (bridge.idcode !== b.idcode) throw new FileError('karttaki köprü bu çip için değil');
  // SPI commands that read with four lines (register BSPI)
  const four = [0x6B, 0x6C, 0xEB, 0xEC].includes(bitRegister(b.data, 31) & 255);
  const info = {kind: 'xflash', ...aboutBit(b, name), format: /\.mcs$/i.test(name) ? 'MCS' : 'BIT', bytes: b.data.length, four};
  return {info, data: program(KIND_XFLASH, bitOperations(bridge), b.data, info, [], {scanBytes: SEGMENT_BYTES, ramBits: four ? 1 : 0})};
}

// --- Programs for microcontrollers ------------------------------------------
// Intel HEX, ELF and BIN files, as a list of segments that start and end at
// multiples of 8, the unit that the flash of some STM32 is written in.

const FLASH_START = 0x08000000;

function parseIntelHex(src) {
  const parts = [];
  let base = 0, line = 0, end = false;
  for (const raw of new TextDecoder('latin1').decode(src).split(/\r\n|\n|\r/)) {
    line++;
    const text = raw.trim();
    if (!text) continue;
    if (end) throw new FileError('dosya sonundan sonra veri var', line);
    if (!/^:([0-9a-f]{2}){5,}$/i.test(text)) throw new FileError('HEX satırı bozuk', line);
    const b = Uint8Array.from(text.slice(1).match(/../g), h => parseInt(h, 16));
    if (b.length !== b[0] + 5) throw new FileError('satır uzunluğu yanlış', line);
    if (b.reduce((a, x) => a + x, 0) & 255) throw new FileError('sağlama toplamı yanlış', line);
    const data = b.subarray(4, -1), type = b[3], word = data[0] * 256 + data[1];
    if (type === 0) parts.push({address: base + b[1] * 256 + b[2], data});
    else if (type === 1) end = true;
    else if (type === 2) base = word * 16;
    else if (type === 4) base = word * 65536;
    else if (type !== 3 && type !== 5) throw new FileError(`HEX kayıt türü ${type} bilinmiyor`, line);
  }
  if (!end) throw new FileError('HEX dosyası yarım: son satır yok');
  return parts;
}

function parseElf(src) {
  const view = new DataView(src.buffer, src.byteOffset, src.length), parts = [];
  const broken = () => new FileError('ELF dosyası bozuk');
  if (src.length < 52) throw broken();
  if (src[4] !== 1 || src[5] !== 1 || view.getUint16(18, true) !== 40) throw new FileError('bu ELF dosyası 32 bit ARM için değil');
  const table = view.getUint32(28, true), size = view.getUint16(42, true), count = view.getUint16(44, true);
  if (size < 32 || table + size * count > src.length) throw broken();
  for (let i = 0; i < count; i++) {
    const at = table + i * size, length = view.getUint32(at + 16, true), offset = view.getUint32(at + 4, true);
    if (view.getUint32(at, true) !== 1 || length === 0) continue;   // Only what is loaded.
    if (offset + length > src.length) throw broken();
    parts.push({address: view.getUint32(at + 12, true), data: src.subarray(offset, offset + length)});   // Where it is stored, not where it runs.
  }
  return parts;
}

function compileFirmware(src, name, address = FLASH_START) {
  let format = 'BIN', parts;
  if (src.length > 4 && src[0] === 0x7f && src[1] === 0x45 && src[2] === 0x4c && src[3] === 0x46) { format = 'ELF'; parts = parseElf(src); }
  else if (/\.(hex|ihex)$/i.test(name)) { format = 'HEX'; parts = parseIntelHex(src); }
  else if (/\.(elf|axf)$/i.test(name)) throw new FileError('bu bir ELF dosyası değil');
  else parts = [{address, data: src}];
  parts = parts.filter(p => p.data.length).sort((a, b) => a.address - b.address);
  if (!parts.length) throw new FileError('dosyada yüklenecek veri yok');

  // Neighbours become one segment, gaps up to 64 bytes are filled.
  const segments = [];
  let bytes = 0;
  for (const p of parts) {
    const end = p.address + p.data.length, last = segments[segments.length - 1];
    if (end > 0x100000000) throw new FileError('adres 32 bitten büyük');
    if (last && p.address < last.end) throw new FileError(`0x${p.address.toString(16)} adresinde iki farklı veri var`);
    if (last && p.address - last.end <= 64) { last.parts.push(p); last.end = end; }
    else segments.push({start: p.address, end, parts: [p]});
    bytes += p.data.length;
  }
  const table = new Uint8Array(segments.length * 12), view = new DataView(table.buffer);
  const outer = segments.map(s => [Math.floor(s.start / 8) * 8, Math.ceil(s.end / 8) * 8]);
  const data = new Uint8Array(outer.reduce((n, [a, b]) => n + b - a, 0)).fill(0xff);
  let at = 0;
  segments.forEach((s, i) => {
    const [from, to] = outer[i];
    [from, to - from, at].forEach((v, k) => view.setUint32(i * 12 + k * 4, v, true));
    for (const p of s.parts) data.set(p.data, at + p.address - from);
    at += to - from;
  });
  const info = {kind: 'firmware', name, format, bytes, start: segments[0].start, end: segments[segments.length - 1].end};
  return {info, data: program(KIND_FIRMWARE, table, data, info, [], {})};
}

if (typeof module !== 'undefined') module.exports = {BRIDGES, compileBit, compileFlash, compileFirmware, compileStapl, compileSvf, svfOperations, svfHeader, parseAca, FileError};

// --- Browser worker --------------------------------------------------------
// {compile: File, limit, address, permanent} -> {info, data} | {tooLarge, info} | {error}
// {stream: File}, after the board has started the action "stream" -> {sent}
// {stop: true} ends a stream.

async function* fileChunks(file) {
  const reader = file.stream().getReader();
  for (;;) {
    const {done, value} = await reader.read();
    if (done) return;
    yield value;
  }
}

const PIECE = 16384;
async function loadBridge(chip) {
  const r = await fetch('/bridge?chip=' + chip, {signal: AbortSignal.timeout(20000)});
  if (!r.ok) throw new FileError('köprü karttan okunamadı');
  return new Uint8Array(await r.arrayBuffer());
}
let stopped = false;

async function sendStream(file) {
  const pause = ms => new Promise(r => setTimeout(r, ms));
  let room = 0, number = 0;
  // Wi-Fi loses a request or an answer now and then. Pieces are numbered, so
  // asking again is safe. The board gives up after 30 seconds without data.
  const ask = async (url, options, timeout) => {
    for (const start = Date.now(); ;) {
      try {
        const r = await fetch(url, {...options, signal: AbortSignal.timeout(timeout)});
        return [r.status, await r.text()];
      } catch (e) {
        if (stopped || Date.now() - start > 25000) throw new FileError('Karta ulaşılamıyor, işlem yarıda kaldı');
        await pause(300);
      }
    }
  };
  // Returns false once the board has stopped the action.
  const send = async piece => {
    for (;;) {
      while (room < piece.length) {
        if (stopped) return false;
        const s = JSON.parse((await ask('/api/status', {}, 5000))[1]);
        if (s.state !== 'running') return false;
        room = s.room;
        if (room < piece.length) await pause(30);
      }
      const [status, text] = await ask('/api/stream?n=' + number, {method: 'POST', headers: {'X-JTAG': '1'}, body: piece}, 8000);
      if (status === 200) { number++; room = Number(text); return true; }
      if (status !== 503) return false;
      room = 0;
    }
  };
  const waiting = new Bytes();
  waiting.data(svfHeader());
  const operations = /\.bit$/i.test(file.name) ? [bitOperations(parseBit(new Uint8Array(await file.arrayBuffer())))] : svfOperations(fileChunks(file), file.size);
  for await (const part of operations) {
    waiting.data(part);
    while (waiting.length >= PIECE) {
      if (stopped || !await send(waiting.buf.slice(0, PIECE))) return;
      waiting.buf.copyWithin(0, PIECE, waiting.length);
      waiting.length -= PIECE;
    }
  }
  if (waiting.length) await send(waiting.result().slice());
}

if (typeof WorkerGlobalScope !== 'undefined' && self instanceof WorkerGlobalScope) {
  self.onmessage = async e => {
    const m = e.data;
    if (m.stop) { stopped = true; return; }
    try {
      if (m.stream) {
        stopped = false;
        await sendStream(m.stream);
        self.postMessage({sent: true});
        return;
      }
      const f = m.compile;
      const r = /\.svf$/i.test(f.name) ? await compileSvf(fileChunks(f), f.size, f.name, m.limit)
        : m.permanent || /\.mcs$/i.test(f.name) ? await compileFlash(new Uint8Array(await f.arrayBuffer()), f.name, loadBridge)
        : /\.bit$/i.test(f.name) ? compileBit(new Uint8Array(await f.arrayBuffer()), f.name)
        : /\.(hex|ihex|bin|elf|axf)$/i.test(f.name) ? compileFirmware(new Uint8Array(await f.arrayBuffer()), f.name, m.address)
        : compileStapl(new Uint8Array(await f.arrayBuffer()), f.name);
      if (!r || r.data.length > m.limit) self.postMessage({tooLarge: true, info: r && r.info});
      else self.postMessage(r, [r.data.buffer]);
    } catch (error) {
      if (!(error instanceof FileError)) console.error(error);
      self.postMessage({error: error instanceof FileError ? error.message : `Beklenmeyen hata: ${error.message}`});
    }
  };
}
