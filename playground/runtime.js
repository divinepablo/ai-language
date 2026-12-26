// Runs a compiled Anvil program. Used by the page's worker and, under Node, by the tests.
//
// Anvil's wasm modules are freestanding: every `extern` function is an import that the
// host supplies (D-0019). These are the C functions the standard library uses, and a few
// more that programs like to declare. There are no files.

class Exit extends Error {
  constructor(code) {
    super(`exit ${code}`);
    this.code = code;
  }
}

/// malloc over memory the program does not use: everything past its initial size.
/// Blocks come in powers of two, each with its size in the 8 bytes before it.
class Heap {
  constructor(memory) {
    this.memory = memory;
    this.top = memory.buffer.byteLength;
    this.free = new Map(); // block size -> addresses
  }
  view() {
    return new DataView(this.memory.buffer);
  }
  allocate(size) {
    let block = 16;
    while (block < size + 8) block *= 2;
    const reused = this.free.get(block)?.pop();
    if (reused) return reused;
    const end = this.top + block + 8;
    const missing = Math.ceil((end - this.memory.buffer.byteLength) / 65536);
    if (missing > 0) {
      if (end > MaxMemory) return 0;
      try {
        this.memory.grow(Math.max(missing, 16));
      } catch {
        return 0;
      }
    }
    const address = this.top + 8;
    this.top += block;
    this.view().setUint32(address - 8, block, true);
    return address;
  }
  size(address) {
    return this.view().getUint32(address - 8, true) - 8;
  }
  release(address) {
    if (!address) return;
    const block = this.size(address) + 8;
    if (!this.free.has(block)) this.free.set(block, []);
    this.free.get(block).push(address);
  }
}

const MaxMemory = 256 * 1024 * 1024;
const MaxOutput = 200_000;

/// Runs `wasm` (bytes, or a compiled module) and returns { code, problem }: main's result as
/// an exit code, and what stopped the program if it did not get there. Output goes to
/// `write`, in chunks of bytes. `system` gives a program more than the playground does:
/// `args` for main, `env`, `files` (path -> bytes) that can be read, `maxOutput`.
export async function run(wasm, write, { args = [], env = {}, files = {}, maxOutput = MaxOutput } = {}) {
  let heap, exports;
  let pending = [], written = 0;
  const flush = () => {
    if (pending.length) write(new Uint8Array(pending));
    pending = [];
  };
  const emit = (byte) => {
    if (++written > maxOutput) throw new Error('stopped: too much output');
    pending.push(byte);
    if (byte === 10 || pending.length >= 4096) flush();
  };
  const bytes = () => new Uint8Array(exports.memory.buffer);
  const length = (p) => bytes().indexOf(0, p) - p;
  const send = (p, count) => {
    for (const byte of bytes().slice(p, p + count)) emit(byte);
    return count;
  };
  const string = (p) => new TextDecoder().decode(bytes().slice(p, p + length(p)));
  const place = (text) => {
    const encoded = new TextEncoder().encode(text + '\0'), p = heap.allocate(encoded.length);
    bytes().set(encoded, p);
    return p;
  };
  const open = []; // files; a FILE pointer is the place in here, from 1
  const compare = (a, b, count, text) => {
    const m = bytes();
    for (let i = 0; i < count; i++) {
      if (m[a + i] !== m[b + i]) return m[a + i] - m[b + i];
      if (text && m[a + i] === 0) return 0;
    }
    return 0;
  };

  const libc = {
    putchar: (c) => (emit(c & 255), c),
    puts: (s) => (send(s, length(s)), emit(10), 0),
    write: (file, p, count) => send(p, count),
    getchar: () => -1,
    fopen: (path, mode) => {
      const contents = bytes()[mode] === 114 && files[string(path)]; // 'r'
      return contents ? open.push({ contents, at: 0 }) : 0;
    },
    fclose: (file) => (open[file - 1] ? 0 : -1),
    fread: (p, size, count, file) => {
      const from = open[file - 1];
      if (!from) return 0;
      const part = from.contents.subarray(from.at, from.at + (size >>> 0) * (count >>> 0));
      bytes().set(part, p);
      from.at += part.length;
      return Math.floor(part.length / size);
    },
    getenv: (name) => (Object.hasOwn(env, string(name)) ? place(env[string(name)]) : 0),
    fwrite: () => 0,
    fflush: () => 0,
    remove: () => -1,
    malloc: (size) => heap.allocate(size >>> 0),
    calloc: (count, size) => {
      const p = heap.allocate((count >>> 0) * (size >>> 0));
      if (p) bytes().fill(0, p, p + count * size);
      return p;
    },
    realloc: (old, size) => {
      const p = heap.allocate(size >>> 0);
      if (p && old) {
        bytes().copyWithin(p, old, old + Math.min(heap.size(old), size >>> 0));
        heap.release(old);
      }
      return p;
    },
    free: (p) => heap.release(p),
    memcpy: (to, from, count) => (bytes().copyWithin(to, from, from + count), to),
    memmove: (to, from, count) => (bytes().copyWithin(to, from, from + count), to),
    memset: (p, value, count) => (bytes().fill(value, p, p + count), p),
    memcmp: (a, b, count) => compare(a, b, count >>> 0, false),
    strlen: length,
    strcmp: (a, b) => compare(a, b, Infinity, true),
    abs: (n) => Math.abs(n) | 0,
    exit: (code) => { throw new Exit(code); },
    abort: () => { throw new Exit(134); },
    signal: () => 0, // a crash in wasm is an exception, reported below
    raise: () => { throw new Exit(134); },
  };
  for (const name of ['sin', 'cos', 'tan', 'sqrt', 'pow', 'floor', 'ceil', 'fabs', 'exp', 'log'])
    libc[name] = name === 'fabs' ? Math.abs : Math[name];

  try {
    const module = wasm instanceof WebAssembly.Module ? wasm : await WebAssembly.compile(wasm);
    const imports = {};
    for (const { name } of WebAssembly.Module.imports(module))
      imports[name] = libc[name] ?? (() => {
        throw new Error(`the C function '${name}' is not available in the playground`);
      });
    exports = (await WebAssembly.instantiate(module, { env: imports })).exports;
    heap = new Heap(exports.memory);
    const argv = args.length ? heap.allocate(4 * args.length + 4) : 0;
    args.map(place).concat(args.length ? 0 : []).forEach((p, i) => heap.view().setUint32(argv + 4 * i, p, true));
    const code = (exports.main(args.length, argv) ?? 0) & 255;
    flush();
    return { code };
  } catch (error) {
    flush();
    if (error instanceof Exit) return { code: error.code & 255 };
    const recursion = error instanceof RangeError;
    return {
      code: 1,
      problem: recursion ? 'out of stack, probably by endless recursion' : error.message,
    };
  }
}
