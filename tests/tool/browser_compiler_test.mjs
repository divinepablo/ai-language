// The compiler that the website's playground runs in the browser: anvilc1 as WebAssembly,
// and playground/codegen.js behind it.
//
// Programs have to do the same as when LLVM compiles them for wasm32. The largest of them
// is anvilc1 itself, which then has to compile the others as before.
//
// Usage: node browser_compiler_test.mjs <anvilc1> <workdir>

import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { build, selfHost, selfHostEnv, wasmFlags } from '../../playground/build.mjs';
import { generate } from '../../playground/codegen.js';
import { compile } from '../../playground/compiler.js';
import { run } from '../../playground/runtime.js';

const [anvilc1, work] = process.argv.slice(2);
const root = path.resolve(import.meta.dirname, '../..');
fs.rmSync(work, { recursive: true, force: true });
build(anvilc1, work);
const compiler = await WebAssembly.compile(fs.readFileSync(path.join(work, 'anvilc1.wasm')));
const library = JSON.parse(fs.readFileSync(path.join(work, 'library.json')));

async function outcome(wasm) {
  let text = '';
  const result = await run(wasm, (bytes) => { text += Buffer.from(bytes).toString('latin1'); });
  return { text, ...result };
}
function llvm(file, ...options) {
  const module = path.join(work, 'llvm.wasm');
  execFileSync(anvilc1, [file, '-O1', ...options, ...wasmFlags, '-o', module], { stdio: 'pipe' });
  return fs.readFileSync(module);
}
const mirOf = (file, options, env) => execFileSync(anvilc1, [file, '--emit=mir', ...options],
  { encoding: 'latin1', maxBuffer: 1 << 28, env, stdio: 'pipe' });

// Programs of several files, with and without checks.
let compared = 0;
for (const directory of ['tests/golden', 'tests/cross', 'tests/tool/browser']) {
  for (const name of fs.readdirSync(path.join(root, directory)).filter((name) => name.endsWith('.anv'))) {
    const file = path.join(root, directory, name);
    for (const options of [[], ['--checks']]) {
      let mir;
      try {
        mir = mirOf(file, options);
      } catch {
        continue; // meant to be wrong
      }
      const ours = await outcome(generate(mir));
      assert.deepEqual(ours, await outcome(llvm(file, ...options)), `${directory}/${name} ${options}`);
      compared++;
    }
  }
}
assert(compared >= 20, `${compared} programs compared`);

// The tour, through the whole of it: source to output.
const tour = fs.readFileSync(path.join(root, 'docs/TOUR.md'), 'utf8').replaceAll('\r\n', '\n');
const examples = Array.from(tour.matchAll(/^```anvil\n(module [^]*?)^```\n[^]*?^```text output\n([^]*?)^```/gm));
assert(examples.length >= 9, 'the tour has examples');
for (const [, code, expected] of examples) {
  const { wasm, errors } = await compile(code, compiler, library);
  assert.equal(errors, undefined);
  assert.deepEqual(await outcome(wasm), { text: expected, code: 0 });
}

// The compiler, compiled by its own code generator, makes the same of every example.
const again = await WebAssembly.compile(generate(mirOf(selfHost, [], selfHostEnv)));
for (const [, code] of examples)
  assert.deepEqual(await compile(code, again, library), await compile(code, compiler, library));

// Errors are those of the real compiler.
const wrong = 'module p\n\nmain :: fn() -> i32 {\n    return nope\n}\n';
assert.match((await compile(wrong, compiler, library)).errors, /^error\[E0200\][^]*--> program\.anv:4:12/);
assert.match((await compile('module p\n', compiler, library)).errors, /main/);
assert.match((await compile('module p\n\nuse nope\n', compiler, library)).errors, /E0500/);

// Panics name the place, and running out of stack is an error and not nonsense.
const outOfBounds = 'module p\n\nmain :: fn() -> i32 {\n    a: [3]i32\n    for i in 0..4 {\n        a[i] = i\n    }\n    return 0\n}\n';
const panic = await outcome((await compile(outOfBounds, compiler, library)).wasm);
assert.match(panic.text, /^panic: index 3 is out of bounds; the length is 3\n  at .*program\.anv:6:/);
assert.equal(panic.code, 134);
const endless = 'module p\n\nf :: fn(n: i32) -> i32 {\n    a: [100]i32\n    a[n % 100] = n\n    return f(n + 1) + a[1]\n}\n\nmain :: fn() -> i32 {\n    return f(0)\n}\n';
assert.match((await outcome((await compile(endless, compiler, library)).wasm)).problem, /out of (stack|bounds)/);

// Long functions: what a program nests is limited, what follows on each other is not.
const long = `module p\n\nmain :: fn() -> i32 {\n    n := 0\n${'    if n >= 0 {\n        n += 1\n    }\n'.repeat(5000)}    return n % 7\n}\n`;
assert.deepEqual(await outcome((await compile(long, compiler, library)).wasm), { text: '', code: 5000 % 7 });

console.log(`ok: ${compared} programs as with LLVM, ${examples.length} examples, the compiler itself`);
