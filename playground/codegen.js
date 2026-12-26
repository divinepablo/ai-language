// The playground's code generator: MIR text in, a WebAssembly module out.
//
// It does what compiler/src/backend/llvm/llvm_backend.cpp does for wasm32, without LLVM,
// which is too large to send to a browser. It hardly optimises; the browser's own compiler
// does that. tests/tool/browser_compiler_test.mjs compares the two.

import { isAggregate, parse } from './mir.js';

const Code = { i32: 0x7f, i64: 0x7e, f32: 0x7d, f64: 0x7c };
const Page = 65536;
const StackSize = 1 << 20; // below everything else, so that overflowing it is an error

// --- Bytes ------------------------------------------------------------------------------

const unsigned = (value) => {
  const bytes = [];
  do {
    const rest = Math.floor(value / 128);
    bytes.push((value % 128) | (rest ? 0x80 : 0));
    value = rest;
  } while (value);
  return bytes;
};
/// For an integer of up to 64 bits, as a BigInt.
const signed = (value) => {
  const bytes = [];
  for (;;) {
    const byte = Number(value & 0x7fn);
    value >>= 7n;
    if ((value === 0n && !(byte & 0x40)) || (value === -1n && byte & 0x40))
      return [...bytes, byte];
    bytes.push(byte | 0x80);
  }
};
const append = (to, bytes) => { for (const byte of bytes) to.push(byte); };
const vector = (items) => {
  const bytes = unsigned(items.length);
  for (const item of items) append(bytes, item);
  return bytes;
};
const text = (string) => {
  const bytes = new TextEncoder().encode(string);
  return [...unsigned(bytes.length), ...bytes];
};
const number = (value) =>
  value === 'inf' ? Infinity : value === '-inf' ? -Infinity : Number(value);
const float = (type, value) => {
  const view = new DataView(new ArrayBuffer(type === 'f32' ? 4 : 8));
  if (type === 'f32') view.setFloat32(0, number(value), true);
  else view.setFloat64(0, number(value), true);
  return new Uint8Array(view.buffer);
};

// --- Instructions -----------------------------------------------------------------------

const Op = {
  unreachable: 0x00, block: 0x02, loop: 0x03, end: 0x0b, br: 0x0c, brIf: 0x0d, ret: 0x0f,
  call: 0x10, callIndirect: 0x11, drop: 0x1a, get: 0x20, set: 0x21, tee: 0x22, getGlobal: 0x23, setGlobal: 0x24,
  i32: 0x41, i64: 0x42, eqz: 0x45, add: 0x6a, sub: 0x6b, mul: 0x6c, and: 0x71,
  extend8: 0xc0, extend16: 0xc1, wrap: 0xa7, extendS: 0xac, extendU: 0xad,
};
const Void = 0x40;

const Arithmetic = {
  iadd: [0x6a, 0x7c], isub: [0x6b, 0x7d], imul: [0x6c, 0x7e], sdiv: [0x6d, 0x7f], udiv: [0x6e, 0x80],
  srem: [0x6f, 0x81], urem: [0x70, 0x82], and: [0x71, 0x83], or: [0x72, 0x84], xor: [0x73, 0x85],
  shl: [0x74, 0x86], ashr: [0x75, 0x87], lshr: [0x76, 0x88],
};
const FloatArithmetic = {
  fneg: [0x8c, 0x9a], fadd: [0x92, 0xa0], fsub: [0x93, 0xa1], fmul: [0x94, 0xa2], fdiv: [0x95, 0xa3],
};
const Compare = {
  i32: { eq: 0x46, ne: 0x47, slt: 0x48, ult: 0x49, sgt: 0x4a, ugt: 0x4b, sle: 0x4c, ule: 0x4d, sge: 0x4e, uge: 0x4f },
  i64: { eq: 0x51, ne: 0x52, slt: 0x53, ult: 0x54, sgt: 0x55, ugt: 0x56, sle: 0x57, ule: 0x58, sge: 0x59, uge: 0x5a },
  f32: { eq: 0x5b, ne: 0x5c, slt: 0x5d, ult: 0x5d, sgt: 0x5e, ugt: 0x5e, sle: 0x5f, ule: 0x5f, sge: 0x60, uge: 0x60 },
  f64: { eq: 0x61, ne: 0x62, slt: 0x63, ult: 0x63, sgt: 0x64, ugt: 0x64, sle: 0x65, ule: 0x65, sge: 0x66, uge: 0x66 },
};
const ToFloat = { // from i32 signed, unsigned, i64 signed, unsigned
  f32: [0xb2, 0xb3, 0xb4, 0xb5], f64: [0xb7, 0xb8, 0xb9, 0xba],
};

/// The load or store for a type, and log2 of its size.
function access(type, store) {
  const { wasm, size } = type, sign = type.signed;
  const shift = Math.log2(size);
  if (wasm === 'f32') return [store ? 0x38 : 0x2a, shift];
  if (wasm === 'f64') return [store ? 0x39 : 0x2b, shift];
  if (wasm === 'i64') return [store ? 0x37 : 0x29, shift];
  if (size === 4) return [store ? 0x36 : 0x28, shift];
  if (size === 2) return [store ? 0x3b : sign ? 0x2e : 0x2f, shift];
  return [store ? 0x3a : sign ? 0x2c : 0x2d, shift];
}

// --- Control flow -----------------------------------------------------------------------

/// The blocks that can be reached, as nodes { insts, order, next, parent, kids, loop } in
/// reverse postorder. `parent` is the immediate dominator, `loop` the blocks of the loop that
/// starts here, or null.
function flow(blocks) {
  const nodes = blocks.map((insts) => ({ insts, order: -1, from: [], kids: [], loop: null, parent: null }));
  const next = (node) => (node.insts.at(-1).targets ?? []).map((id) => nodes[id]);
  const postorder = [], seen = new Set([nodes[0]]), path = [[nodes[0], next(nodes[0])]];
  while (path.length) {
    const [node, left] = path.at(-1);
    const target = left.pop();
    if (!target) {
      postorder.push(node);
      path.pop();
    } else if (!seen.has(target)) {
      seen.add(target);
      path.push([target, next(target)]);
    }
  }
  const order = postorder.reverse();
  for (const node of order) node.next = next(node);
  order.forEach((node, i) => { node.order = i; });
  for (const node of order) for (const target of node.next) target.from.push(node);

  // Dominators, after Cooper, Harvey and Kennedy.
  order[0].parent = order[0];
  for (let changed = true; changed;) {
    changed = false;
    for (const node of order.slice(1)) {
      let parent = null;
      for (let other of node.from) {
        if (!other.parent) continue;
        if (!parent) { parent = other; continue; }
        while (parent !== other) {
          while (parent.order > other.order) parent = parent.parent;
          while (other.order > parent.order) other = other.parent;
        }
      }
      if (node.parent !== parent) {
        node.parent = parent;
        changed = true;
      }
    }
  }
  for (const node of order.slice(1)) node.parent.kids.push(node);

  for (const node of order) {
    const back = node.from.filter((other) => other.order >= node.order);
    if (!back.length) continue;
    node.loop = new Set([node]);
    while (back.length) {
      const inside = back.pop();
      if (node.loop.has(inside)) continue;
      node.loop.add(inside);
      back.push(...inside.from);
    }
  }
  return order;
}

// --- Functions --------------------------------------------------------------------------

/// Writes the code of one function. A value is { type } and one of
///   constant        the instruction that makes it
///   local           where it is
///   local, offset   an address: that of a local, which never changes, and something added
class FunctionEmitter {
  constructor(module, fn) {
    this.module = module;
    this.fn = fn;
    this.code = [];
    this.nodes = flow(fn.blocks);
    this.hidden = isAggregate(fn.type.result) ? 1 : 0; // the address for the result (D-0017)
    this.parameters = module.signature(fn.type).params.length;
    this.locals = []; // wasm types, of those after the parameters
    this.free = { i32: [], i64: [], f32: [], f64: [] };
    this.values = [];
    this.labels = []; // the wasm blocks around the current place, and what `br` to them reaches
    this.frame = 0;
  }

  emit() {
    this.countUses();
    this.placeSlots();
    this.enter();
    this.blocks();
    this.put(Op.unreachable, Op.end); // every path has returned
    const groups = [];
    for (const wasm of this.locals) {
      if (groups.at(-1)?.wasm === wasm) groups.at(-1).count++;
      else groups.push({ wasm, count: 1 });
    }
    const body = vector(groups.map(({ wasm, count }) => [...unsigned(count), Code[wasm]]));
    append(body, this.code);
    const sized = unsigned(body.length);
    append(sized, body);
    return sized;
  }

  /// Which values are used in one block only, and how often: their locals can be shared.
  countUses() {
    this.uses = [];
    for (const node of this.nodes) for (const inst of node.insts) {
      if (inst.out) this.uses[inst.out] = { left: 0, node, shared: true };
      for (const id of inst.args) {
        const use = this.uses[id];
        if (use.node !== node) use.shared = false;
        use.left++;
      }
    }
  }

  /// A slot whose address is only loaded from and stored to lives in a local. The others
  /// are on a stack in memory, as are the aggregates that calls return.
  placeSlots() {
    const { slots, parameters } = this.fn;
    const slotOf = []; // by value
    const inMemory = slots.map(isAggregate);
    this.results = new Map(); // call -> offset
    for (const node of this.nodes) for (const inst of node.insts) {
      if (inst.op === 'slotaddr') slotOf[inst.out] = inst.index;
      inst.args.forEach((id, i) => {
        const slot = slotOf[id];
        if (slot === undefined) return;
        const plain = i === 0 && (inst.op === 'store' || (inst.op === 'load' && inst.type === slots[slot]));
        if (!plain) inMemory[slot] = true;
      });
      if (inst.op === 'call' || inst.op === 'calli') {
        inst.type ??= this.module.find(inst.name).type;
        if (isAggregate(inst.type.result)) this.results.set(inst, this.reserve(inst.type.result));
      }
    }
    this.slots = slots.map((type, i) => {
      const parameter = i < parameters ? this.hidden + i : -1;
      if (parameter >= 0 && isAggregate(type)) return { type, local: parameter, offset: 0 };
      if (!inMemory[i]) return { type, local: parameter >= 0 ? parameter : this.local(type.wasm) };
      return { type, parameter, offset: this.reserve(type) };
    });
    this.frame = Math.ceil(this.frame / 16) * 16;
    if (!this.frame) return;
    this.base = this.local('i32');
    for (const slot of this.slots) slot.local ??= this.base;
  }

  reserve(type) {
    const offset = Math.ceil(this.frame / type.align) * type.align;
    this.frame = offset + type.size;
    return offset;
  }

  enter() {
    if (!this.frame) return;
    this.index(Op.getGlobal, 0);
    this.integer(this.frame);
    this.put(Op.sub);
    this.index(Op.tee, this.base);
    this.index(Op.setGlobal, 0);
    for (const { type, parameter, offset, local } of this.slots) {
      if (parameter === undefined) continue; // not in this frame
      if (parameter >= 0) {
        this.index(Op.get, local);
        this.index(Op.get, parameter);
        this.access(type, true, offset);
      } else {
        this.address(local, offset); // slots start zeroed (D-0007)
        this.zero(type.size);
      }
    }
  }

  leave() {
    if (this.frame) {
      this.address(this.base, this.frame);
      this.index(Op.setGlobal, 0);
    }
    this.put(Op.ret);
  }

  // --- Blocks ---------------------------------------------------------------------------

  /// The code of a block comes right after the end of a wasm `block`, and jumping to it is
  /// leaving that. The dominator tree says where the `block` starts (Ramsey, "Beyond
  /// Relooper", but with every node treated as a merge). What is left to do is on a stack
  /// of our own, because a long function would overflow the real one.
  blocks() {
    const work = [() => this.tree(this.nodes[0], work)];
    while (work.length) work.pop()();
  }

  tree(node, work) {
    const kids = node.kids.toSorted((a, b) => a.order - b.order);
    const inside = kids.filter((kid) => !node.loop || node.loop.has(kid));
    const outside = kids.filter((kid) => !inside.includes(kid));
    const open = (op, target) => () => {
      this.put(op, Void);
      this.labels.push({ op, target });
    };
    const close = () => {
      this.put(Op.end);
      this.labels.pop();
    };
    const steps = [];
    for (const kid of outside.toReversed()) steps.push(open(Op.block, kid));
    if (node.loop) steps.push(open(Op.loop, node));
    for (const kid of inside.toReversed()) steps.push(open(Op.block, kid));
    steps.push(() => { for (const inst of node.insts) this.instruction(inst, node); });
    for (const kid of inside) steps.push(close, () => this.tree(kid, work));
    if (node.loop) steps.push(close);
    for (const kid of outside) steps.push(close, () => this.tree(kid, work));
    append(work, steps.reverse());
  }

  jump(op, target) {
    const at = this.labels.findLastIndex((label) => label.target === target);
    if (at < 0) throw new Error('control flow that WebAssembly cannot express');
    this.index(op, this.labels.length - 1 - at);
  }

  /// Whether `target` comes right after this, so that there is no need to jump.
  next(target) {
    const last = this.labels.at(-1);
    return last?.target === target && last.op === Op.block;
  }

  go(target) {
    if (!this.next(target)) this.jump(Op.br, target);
  }

  // --- Pieces of code -------------------------------------------------------------------

  put(...bytes) {
    append(this.code, bytes);
  }

  index(op, value) {
    this.put(op, ...unsigned(value));
  }

  local(wasm) {
    this.locals.push(wasm);
    return this.parameters + this.locals.length - 1;
  }

  integer(value) {
    this.put(Op.i32, ...signed(BigInt(value | 0)));
  }

  access(type, store, offset = 0) {
    const [op, shift] = access(type, store);
    this.put(op, shift, ...unsigned(offset));
  }

  address(local, offset) {
    this.index(Op.get, local);
    if (!offset) return;
    this.integer(offset);
    this.put(Op.add);
  }

  zero(size) { // at the address on the stack
    this.integer(0);
    this.integer(size);
    this.put(0xfc, 11, 0); // memory.fill
  }

  copy(size) { // between the addresses on the stack
    this.integer(size);
    this.put(0xfc, 10, 0, 0); // memory.copy
  }

  // --- Values ---------------------------------------------------------------------------

  type(id) {
    return this.values[id].type;
  }

  /// Puts a value on the stack.
  use(id) {
    const value = this.values[id];
    if (value.constant) return this.put(...value.constant);
    this.address(value.local, value.offset);
    this.used(id);
  }

  used(id) {
    const { type, local, offset } = this.values[id], use = this.uses[id];
    if (--use.left === 0 && use.shared && offset === undefined) this.free[type.wasm].push(local);
  }

  /// Puts an address on the stack, or most of it: what it returns has to be added.
  pointer(id) {
    const { local, offset } = this.values[id];
    if (!offset) return this.use(id), 0;
    this.index(Op.get, local);
    return offset;
  }

  /// Takes the value of an instruction from the stack.
  define(id, type) {
    const use = this.uses[id];
    if (!use?.left) return this.put(Op.drop);
    const local = (use.shared && this.free[type.wasm].length)
      ? this.free[type.wasm].pop() : this.local(type.wasm);
    this.values[id] = { type, local };
    this.index(Op.set, local);
  }

  /// Integers below 32 bits are kept extended, as their type is signed or not.
  narrow(type) {
    if (type.wasm !== 'i32' || type.size === 4) return;
    if (type.signed) return this.put(type.size === 1 ? Op.extend8 : Op.extend16);
    this.integer(type.name === 'bool' ? 1 : type.size === 1 ? 0xff : 0xffff);
    this.put(Op.and);
  }

  constant(type, value) {
    if (type.wasm === 'f32') return [0x43, ...float('f32', value)];
    if (type.wasm === 'f64') return [0x44, ...float('f64', value)];
    const bits = type.size * 8;
    const wrap = type.signed || type.size >= 4 ? BigInt.asIntN : BigInt.asUintN;
    return [type.wasm === 'i64' ? Op.i64 : Op.i32, ...signed(wrap(bits, BigInt(value)))];
  }

  /// Between i32 and i64, for what is on the stack.
  resize(from, to) {
    if (from.wasm === 'i64' && to.wasm === 'i32') this.put(Op.wrap);
    if (from.wasm === 'i32' && to.wasm === 'i64') this.put(from.signed ? Op.extendS : Op.extendU);
  }

  // --- Instructions ---------------------------------------------------------------------

  instruction(inst, node) {
    const { op, args, type, out } = inst;
    const { module } = this;
    const i32 = module.types.get('i32'), address = module.types.get('^u8');
    switch (op) {
      case 'const': case 'fconst':
        this.values[out] = { type, constant: this.constant(type, inst.value) };
        return;
      case 'str':
        this.values[out] = { type: address, constant: this.constant(i32, module.string(inst.index)) };
        return;
      case 'globaladdr':
        this.values[out] = { type: address, constant: this.constant(i32, module.globals.get(inst.name)) };
        return;
      case 'fnaddr':
        this.values[out] = { type: address, constant: this.constant(i32, module.pointerTo(inst.name)) };
        return;
      case 'sizeof':
        this.values[out] = { type: module.types.get('usize'), constant: this.constant(i32, inst.size) };
        return;
      case 'slotaddr': {
        const slot = this.slots[inst.index];
        this.values[out] = { type: address, local: slot.local, offset: slot.offset, slot };
        return;
      }
      case 'fieldaddr': {
        const { local, offset } = this.values[args[0]];
        if (offset !== undefined) {
          this.values[out] = { type: address, local, offset: offset + inst.offset };
          return;
        }
        this.use(args[0]);
        this.integer(inst.offset);
        this.put(Op.add);
        return this.define(out, address);
      }
      case 'load': {
        const { slot, local } = this.values[args[0]];
        if (slot && slot.offset === undefined) this.index(Op.get, local);
        else this.access(type, false, this.pointer(args[0]));
        return this.define(out, type);
      }
      case 'store': {
        const { slot, local } = this.values[args[0]];
        if (slot && slot.offset === undefined) {
          this.use(args[1]);
          return this.index(Op.set, local);
        }
        const offset = this.pointer(args[0]);
        this.use(args[1]);
        return this.access(this.type(args[1]), true, offset);
      }
      case 'ptradd': {
        this.use(args[0]);
        this.use(args[1]);
        this.resize(this.type(args[1]), i32);
        const { size } = type.element;
        if (size !== 1) {
          this.integer(size);
          this.put(Op.mul);
        }
        this.put(Op.add);
        return this.define(out, type);
      }
      case 'memcopy':
        this.use(args[0]);
        this.use(args[1]);
        return this.copy(type.size);
      case 'memzero':
        this.use(args[0]);
        return this.zero(type.size);
      case 'icmp': case 'fcmp':
        this.use(args[0]);
        this.use(args[1]);
        this.put(Compare[this.type(args[0]).wasm][inst.sub]);
        return this.define(out, module.types.get('bool'));
      case 'cast':
        this.use(args[0]);
        this.cast(inst, inst.source ?? this.type(args[0]));
        return this.define(out, type);
      case 'call':
        return this.call(inst, args, () => {
          this.index(Op.call, module.indexOf(inst.name));
          // A C function need not extend what it returns.
          if (module.find(inst.name).external) this.narrow(type.result);
        });
      case 'calli':
        return this.call(inst, args.slice(1), () => {
          this.use(args[0]);
          this.index(Op.callIndirect, module.signature(type).index);
          this.put(0);
        });
      case 'br':
        return this.go(node.next[0]);
      case 'condbr': {
        const [yes, no] = node.next;
        this.use(args[0]);
        if (this.next(yes)) {
          this.put(Op.eqz);
          return this.jump(Op.brIf, no);
        }
        this.jump(Op.brIf, yes);
        return this.go(no);
      }
      case 'ret':
        if (!args.length) return this.leave();
        if (this.hidden) {
          this.index(Op.get, 0);
          this.use(args[0]);
          this.copy(this.fn.type.result.size);
        } else {
          this.use(args[0]);
        }
        return this.leave();
      case 'unreachable':
        return this.put(Op.unreachable);
    }
    const wide = type.wasm === 'i64' || type.wasm === 'f64' ? 1 : 0;
    const code = (type.wasm[0] === 'f' ? FloatArithmetic : Arithmetic)[op];
    if (!code) throw new Error(`unknown instruction '${op}'`);
    this.use(args[0]);
    if (args.length > 1) {
      this.use(args[1]);
      this.resize(this.type(args[1]), type); // a shift count can have any type
    }
    this.put(code[wide]);
    if (['iadd', 'isub', 'imul', 'sdiv', 'shl'].includes(op)) this.narrow(type);
    this.define(out, type);
  }

  call(inst, args, code) {
    const { out, type: { result } } = inst;
    const place = this.results.get(inst);
    if (place !== undefined) this.address(this.base, place);
    for (const id of args) this.use(id);
    code();
    if (place !== undefined) {
      this.values[out] = { type: this.module.types.get('^u8'), local: this.base, offset: place };
    } else if (result.wasm) {
      this.define(out, result);
    }
  }

  cast({ sub, type }, from) {
    switch (sub) {
      case 'same': case 'ptrcast':
        return;
      case 'int': case 'boolext': case 'ptrtoint': case 'inttoptr':
        this.resize(from, type);
        return this.narrow(type);
      case 'fpext':
        return this.put(0xbb);
      case 'fptrunc':
        return this.put(0xb6);
      case 'sitofp': case 'uitofp':
        return this.put(ToFloat[type.wasm][(from.wasm === 'i64' ? 2 : 0) + (sub === 'uitofp' ? 1 : 0)]);
      case 'fptosi': case 'fptoui': // the kind that does not trap, as LLVM uses
        this.put(0xfc, (type.wasm === 'i64' ? 4 : 0) + (from.wasm === 'f64' ? 2 : 0) + (sub === 'fptoui' ? 1 : 0));
        return this.narrow(type);
      default:
        throw new Error(`unknown cast '${sub}'`);
    }
  }
}

// --- The module -------------------------------------------------------------------------

const Section = { type: 1, import: 2, function: 3, table: 4, memory: 5, global: 6, export: 7, element: 9, code: 10, data: 11 };

class ModuleEmitter {
  constructor({ types, strings, globals, functions }) {
    this.types = types;
    this.functions = functions;
    this.signatures = new Map(); // by spelling -> { params, results, index }
    this.pointers = []; // the functions whose address is taken; a null pointer calls none

    // Behind the stack: the variables, and then the strings.
    let end = StackSize;
    this.data = []; // [address, bytes]
    this.globals = new Map();
    for (const { name, type, value } of globals) {
      const address = Math.ceil(end / type.align) * type.align;
      this.globals.set(name, address);
      end = address + type.size;
      if (value !== '0') this.data.push([address, this.bytes(type, value)]);
    }
    this.strings = strings.map((bytes) => {
      const address = end;
      this.data.push([address, bytes]);
      end += bytes.length + 1; // a NUL, for C
      return address;
    });
    this.end = end;
  }

  bytes(type, value) {
    if (type.wasm[0] === 'f') return float(type.wasm, value);
    return new Uint8Array(new BigInt64Array([BigInt.asIntN(64, BigInt(value))]).buffer, 0, type.size);
  }

  string(index) {
    return this.strings[index];
  }

  find(name) {
    return this.functions.get(name);
  }

  indexOf(name) {
    return this.indices.get(name);
  }

  pointerTo(name) {
    let index = this.pointers.indexOf(name);
    if (index < 0) index = this.pointers.push(name) - 1;
    return index + 1;
  }

  signature({ params, result }) {
    const hidden = isAggregate(result);
    const signature = {
      params: [...(hidden ? ['i32'] : []), ...params.map((type) => type.wasm ?? 'i32')],
      results: hidden || !result.wasm ? [] : [result.wasm],
    };
    const key = `${signature.params} ${signature.results}`;
    if (!this.signatures.has(key))
      this.signatures.set(key, { ...signature, index: this.signatures.size });
    return this.signatures.get(key);
  }

  /// The functions that the program can get to.
  reachable() {
    const names = new Set(['main']);
    for (const name of names) for (const block of this.find(name).blocks) for (const inst of block)
      if (inst.op === 'call' || inst.op === 'fnaddr') names.add(inst.name);
    return Array.from(names, (name) => this.find(name));
  }

  emit() {
    const all = this.reachable();
    const imported = all.filter((fn) => fn.external), defined = all.filter((fn) => !fn.external);
    this.indices = new Map([...imported, ...defined].map((fn, i) => [fn.name, i]));
    const types = all.map((fn) => this.signature(fn.type).index);
    const typeOf = new Map(all.map((fn, i) => [fn, unsigned(types[i])]));
    const code = defined.map((fn) => new FunctionEmitter(this, fn).emit());

    const module = [0, 0x61, 0x73, 0x6d, 1, 0, 0, 0];
    const section = (id, items) => {
      if (!items.length) return;
      const body = vector(items);
      module.push(id);
      append(module, unsigned(body.length));
      append(module, body);
    };
    const at = (value) => [Op.i32, ...signed(BigInt(value)), Op.end];
    const kinds = (list) => vector(list.map((wasm) => [Code[wasm]]));
    section(Section.type, Array.from(this.signatures.values(),
      ({ params, results }) => [0x60, ...kinds(params), ...kinds(results)]));
    section(Section.import, imported.map((fn) => [...text('env'), ...text(fn.name), 0, ...typeOf.get(fn)]));
    section(Section.function, defined.map((fn) => typeOf.get(fn)));
    section(Section.table, [[0x70, 0, ...unsigned(this.pointers.length + 1)]]);
    section(Section.memory, [[0, ...unsigned(Math.ceil(this.end / Page))]]);
    section(Section.global, [[Code.i32, 1, ...at(StackSize)]]); // the stack pointer
    section(Section.export, [
      [...text('memory'), 2, 0],
      [...text('main'), 0, ...unsigned(this.indexOf('main'))],
    ]);
    if (this.pointers.length)
      section(Section.element, [[0, ...at(1), ...vector(this.pointers.map((name) => unsigned(this.indexOf(name))))]]);
    section(Section.code, code);
    section(Section.data, this.data.map(([address, bytes]) => [0, ...at(address), ...unsigned(bytes.length), ...bytes]));
    return new Uint8Array(module);
  }
}

/// `mir` has one character for each byte of the text.
export const generate = (mir) => new ModuleEmitter(parse(mir)).emit();
