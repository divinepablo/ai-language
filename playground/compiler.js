// Compiles Anvil without a server: anvilc1, the compiler written in Anvil, runs as
// WebAssembly and gives MIR, and codegen.js makes a module of that.

import { generate } from './codegen.js';
import { run } from './runtime.js';

const MaxMir = 64 * 1024 * 1024;

/// `compiler` is anvilc1 as a module, and `library` the standard library, as path ->
/// source with paths like "std/io.anv"; build.mjs makes both. Returns { wasm } or { errors }, the compiler's messages.
export async function compile(source, compiler, library) {
  const encoder = new TextEncoder();
  const files = { 'program.anv': encoder.encode(source) };
  for (const [path, text] of Object.entries(library)) files[`stdlib/${path}`] = encoder.encode(text);
  const chunks = [];
  const { code, problem } = await run(compiler, (bytes) => chunks.push(bytes), {
    args: ['anvilc', '--emit=mir', '--checks', 'program.anv'],
    env: { ANVIL_PATH: 'stdlib' }, files, maxOutput: MaxMir,
  });
  if (problem) return { errors: `The compiler stopped: ${problem}\n` };
  if (code) {
    const text = new TextDecoder();
    return { errors: chunks.map((bytes) => text.decode(bytes, { stream: true })).join('') };
  }
  // codegen.js wants a character for each byte, which no TextDecoder gives.
  const mir = chunks.map((bytes) => String.fromCharCode(...bytes)).join('');
  // Elsewhere it is the linker that finds this out.
  if (!/^fn @main\(/m.test(mir)) return { errors: "error: the program has no 'main' function\n" };
  return { wasm: generate(mir) };
}
