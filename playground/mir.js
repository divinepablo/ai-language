// Reads MIR, the text that `anvilc1 --emit=mir` writes (compiler/src/mir/print.cpp), and lays
// its types out for wasm32 the way LLVM does.

const Numbers = {
  bool: [1, 'i32'], i8: [1, 'i32', true], u8: [1, 'i32'], i16: [2, 'i32', true], u16: [2, 'i32'],
  i32: [4, 'i32', true], u32: [4, 'i32'], isize: [4, 'i32', true], usize: [4, 'i32'],
  i64: [8, 'i64', true], u64: [8, 'i64'], f32: [4, 'f32'], f64: [8, 'f64'],
};
const align = (offset, to) => Math.ceil(offset / to) * to;

/// A type has `kind`, `size`, `align`, and by its kind:
///   number, pointer, fn, void   `wasm`, the wasm type of a value; none for void
///   number                      `signed`
///   struct, slice, choice       `offsets` of what `fieldaddr` can ask for
///   pointer, array              `element`
///   fn                          `params`, `result`
class Types {
  constructor() {
    this.known = new Map(); // by spelling
    this.declared = new Map(); // name -> [kind, the types of its fields or of each case]
    for (const [name, [size, wasm, signed = false]] of Object.entries(Numbers))
      this.known.set(name, { kind: 'number', name, size, align: size, wasm, signed });
    this.known.set('void', { kind: 'void', size: 0, align: 1 });
  }

  /// Splits "a, b" where the comma is not inside of brackets.
  static list(text) {
    const parts = [];
    let depth = 0, from = 0;
    for (let i = 0; i < text.length; i++) {
      if (text[i] === '(') depth++;
      else if (text[i] === ')') depth--;
      else if (text[i] === ',' && depth === 0) {
        parts.push(text.slice(from, i));
        from = i + 2;
      }
    }
    if (text.length) parts.push(text.slice(from));
    return parts;
  }

  /// Where the bracket that `text` opens at `at` closes.
  static closing(text, at) {
    for (let depth = 0; ; at++) {
      if (at >= text.length) throw new Error(`unbalanced '${text}'`);
      if (text[at] === '(') depth++;
      else if (text[at] === ')' && --depth === 0) return at;
    }
  }

  declare(name, body) {
    const [, kind, inside] = body.match(/^(struct|choice) \{ ?(.*?) ?\}$/);
    this.declared.set(name, [kind, inside]);
  }

  get(text) {
    let type = this.known.get(text);
    if (type) return type;
    type = this.make(text);
    this.known.set(text, type);
    return type;
  }

  make(text) {
    // What a pointer points to is looked at when somebody asks, so that a struct can
    // contain a pointer to itself.
    const types = this;
    if (text[0] === '^') return {
      kind: 'pointer', size: 4, align: 4, wasm: 'i32',
      get element() { return types.get(text.slice(1)); },
    };
    if (text.startsWith('[]')) return { kind: 'slice', size: 8, align: 4, offsets: [0, 4] };
    if (text[0] === '[') {
      const end = text.indexOf(']');
      const element = this.get(text.slice(end + 1));
      return {
        kind: 'array', element, size: element.size * Number(text.slice(1, end)), align: element.align,
      };
    }
    if (text.startsWith('fn(')) {
      const end = Types.closing(text, 2);
      return {
        kind: 'fn', size: 4, align: 4, wasm: 'i32',
        get params() { return Types.list(text.slice(3, end)).map((one) => types.get(one)); },
        get result() { return types.get(text.slice(end + 5) || 'void'); },
      };
    }
    const [kind, inside] = this.declared.get(text) ?? [];
    if (kind === 'struct') return this.struct(Types.list(inside).map((one) => this.get(one)));
    if (kind === 'choice') {
      // An i32 that says which case, then as many i64 as the largest case needs.
      const payload = Math.max(0, ...Types.list(inside).map((one) =>
        this.struct(Types.list(one.slice(one.indexOf('(') + 1, -1)).map((field) => this.get(field))).size));
      return payload
        ? { kind, size: 8 + align(payload, 8), align: 8, offsets: [0, 8] }
        : { kind, size: 4, align: 4, offsets: [0] };
    }
    throw new Error(`unknown type '${text}'`);
  }

  struct(fields) {
    const offsets = [];
    let size = 0, most = 1;
    for (const field of fields) {
      size = align(size, field.align);
      offsets.push(size);
      size += field.size;
      most = Math.max(most, field.align);
    }
    return { kind: 'struct', size: align(size, most), align: most, offsets };
  }
}

export const isAggregate = (type) => type.offsets !== undefined || type.kind === 'array';

/// The bytes of a string literal, without the quotes. Characters stand for bytes.
function unescape(text) {
  const plain = text.replace(/\\(n|\\|"|x(..))/g, (_, what, hex) =>
    hex ? String.fromCharCode(parseInt(hex, 16)) : what === 'n' ? '\n' : what);
  return Uint8Array.from(plain, (c) => c.charCodeAt(0));
}

/// `text` has one character for each byte of the MIR. An instruction becomes
/// { op, sub, type, args, ... }, with values as numbers and `out` for its result.
export function parse(text) {
  const types = new Types();
  const module = { types, strings: [], globals: [], functions: new Map() };
  const lines = text.split(/\r?\n/); // Windows adds the \r
  for (const line of lines) {
    const declaration = line.match(/^type @(\S+) = (.*)$/);
    if (declaration) types.declare(declaration[1], declaration[2]);
  }
  let fn = null, block = null;
  for (const line of lines) {
    if (line.startsWith('  slot %')) {
      const [, type, note] = line.match(/^  slot %\d+: (.*?)(?: ; (.*))?$/);
      fn.slots.push(types.get(type));
      if (note?.endsWith('(param)')) fn.parameters = fn.slots.length;
    } else if (line.startsWith('  ')) {
      block.push(instruction(line.slice(2), types));
    } else if (/^b\d+:$/.test(line)) {
      block = fn.blocks[Number(line.slice(1, -1))] = [];
    } else if (line.startsWith('fn @') || line.startsWith('extern fn @')) {
      const open = line.indexOf('('), close = Types.closing(line, open);
      const name = line.slice(line.indexOf('@') + 1, open);
      const result = line.slice(close + 1).replace(/ \{$/, '').replace(/^ -> /, '');
      fn = {
        name, external: line.startsWith('extern'), slots: [], parameters: 0, blocks: [],
        type: types.get(`fn${line.slice(open, close + 1)}${result ? ` -> ${result}` : ''}`),
      };
      // Modules that declare the same C function share the first declaration.
      if (!module.functions.has(name)) module.functions.set(name, fn);
    } else if (line.startsWith('str s')) {
      module.strings.push(unescape(line.slice(line.indexOf('"') + 1, -1)));
    } else if (line.startsWith('global @')) {
      const [, name, type, value] = line.match(/^global @([^:]+): (.*) = (.*)$/);
      module.globals.push({ name, type: types.get(type), value });
    }
  }
  return module;
}

const values = (text) => Array.from(text.matchAll(/v(\d+)/g), (match) => Number(match[1]));

function instruction(line, types) {
  const result = line.match(/^v(\d+) = /);
  const out = result ? Number(result[1]) : 0;
  const rest = result ? line.slice(result[0].length) : line;
  const space = rest.indexOf(' ');
  const word = space < 0 ? rest : rest.slice(0, space), tail = space < 0 ? '' : rest.slice(space + 1);
  const dot = word.indexOf('.');
  const op = dot < 0 ? word : word.slice(0, dot);
  // A type can have spaces in it, as `fn(i32, i32) -> i32` does.
  const typed = () => {
    const whole = rest.slice(dot + 1), at = whole.search(/ (?:v\d+(?:, v\d+)*(?:, .*)?|[-+\w.]+)$/);
    return [types.get(whole.slice(0, at)), whole.slice(at + 1)];
  };
  switch (op) {
    case 'const': case 'fconst': {
      const [type, value] = typed();
      return { op, out, type, value, args: [] };
    }
    case 'str':
      return { op, out, index: Number(tail.slice(1)), args: [] };
    case 'icmp': case 'fcmp':
      return { op, out, sub: word.slice(dot + 1), args: values(tail) };
    case 'cast': {
      const [, sub, target] = rest.match(/^cast\.([a-z]+)\.(.*)$/);
      const [, type, value, source] = target.match(/^(.*) v(\d+)(?:, (.*))?$/);
      return {
        op, out, sub, type: types.get(type), args: [Number(value)],
        source: source === undefined ? null : types.get(source),
      };
    }
    case 'slotaddr':
      return { op, out, index: Number(tail.slice(1)), args: [] };
    case 'globaladdr': case 'fnaddr':
      return { op, out, name: tail.slice(1), args: [] };
    case 'fieldaddr': {
      const [, value, owner, field] = tail.match(/^v(\d+), (.*)\.(\d+)$/);
      return { op, out, args: [Number(value)], offset: types.get(owner).offsets[field] };
    }
    case 'sizeof':
      return { op, out, size: types.get(tail).size, args: [] };
    case 'call': {
      const open = tail.indexOf('(');
      return { op, out, name: tail.slice(1, open), args: values(tail.slice(open)) };
    }
    case 'calli': {
      const [, callee, args, type] = tail.match(/^v(\d+)\((.*?)\), (.*)$/);
      return { op, out, type: types.get(type), args: [Number(callee), ...values(args)] };
    }
    case 'br':
      return { op, targets: [Number(tail.slice(1))], args: [] };
    case 'condbr': {
      const [, value, yes, no] = tail.match(/^v(\d+), b(\d+), b(\d+)$/);
      return { op, targets: [Number(yes), Number(no)], args: [Number(value)] };
    }
    case 'store': case 'ret':
      return { op, args: values(tail) };
    case 'unreachable':
      return { op, args: [] };
    default: { // arithmetic, load, ptradd, memcopy, memzero
      const [type, args] = typed();
      return { op, out, type, args: values(args) };
    }
  }
}
