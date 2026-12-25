// The playground from both ends: its server compiles, its runtime runs the result.
//
// Every single-file example of the tour has to print what the tour says it does.
//
// Usage: node playground_test.mjs <python> <anvilc>

import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { run } from '../../playground/runtime.js';

const [python, anvilc] = process.argv.slice(2);
const root = new URL('../../', import.meta.url);
const server = spawn(python, [fileURLToPath(new URL('playground/server.py', root)), '--port', '0',
  '--anvilc', anvilc], { stdio: ['ignore', 'pipe', 'inherit'] });
process.on('exit', () => server.kill());
const address = await new Promise((resolve, reject) => {
  let greeting = '';
  server.stdout.on('data', (data) => { // may come in pieces
    greeting += data;
    if (greeting.includes('\n')) resolve(greeting.match(/http\S+/)[0]);
  });
  server.on('exit', () => reject(new Error('the server ended')));
});

const compile = (body) => fetch(address + 'compile', { method: 'POST', body });
async function output(code) {
  const response = await compile(code);
  assert.equal(response.status, 200, await response.clone().text());
  let text = '';
  const result = await run(await response.arrayBuffer(), (bytes) => {
    text += Buffer.from(bytes).toString();
  });
  return { text, ...result };
}
const program = (body, uses = '') =>
  `module program\n\nuse std.io\n${uses}\nmain :: fn() -> i32 {\n${body}\n    return 0\n}\n`;

const tour = readFileSync(new URL('docs/TOUR.md', root), 'utf8').replaceAll('\r\n', '\n');
const examples = await (await fetch(address + 'examples.json')).json();
assert(examples.length >= 9, 'the tour has examples');
for (const { title, code } of examples) {
  const expected = tour.split(code)[1].match(/```text output\n([^]*?)```/)[1];
  assert.deepEqual(await output(code), { text: expected, code: 0 }, title);
}

let result = await output(program('    a: [3]i32\n    for i in 0..4 {\n        a[i] = i\n    }'));
assert.match(result.text, /^panic: index 3 is out of bounds; the length is 3\n  at .*program\.anv:8:/);
assert.equal(result.code, 134);

result = await output(program('    while true {\n        io.print("x")\n    }'));
assert.match(result.problem, /too much output/);

result = await output('module p\n\nf :: fn(n: i32) -> i32 {\n    return f(n + 1) + 1\n}\n\n' +
  'main :: fn() -> i32 {\n    return f(0)\n}\n');
assert.match(result.problem, /out of (stack|bounds)|recursion/);

result = await output('module p\n\nfork :: extern fn() -> i32\n\nmain :: fn() -> i32 {\n    return fork()\n}\n');
assert.match(result.problem, /'fork' is not available/);

// Memory: reuse, growth, and running out.
result = await output(program(`    for i in 0..2000 {
        p := mem.alloc(100000)
        p[99999] = 1
        mem.free(p)
    }
    held := 0
    while cast(usize, mem.alloc(1000000)) != 0 {
        held += 1
    }
    if held > 50 && held < 300 {
        io.println("ok")
    }`, 'use std.mem\n'));
assert.deepEqual(result, { text: 'ok\n', code: 0 });

const wrong = await compile(program('    return nope'));
assert.equal(wrong.status, 422);
assert.match(await wrong.text(), /^error\[E0200\][^]*program\.anv:6:12/);
assert.equal((await compile('x'.repeat(70000))).status, 413);
assert.equal((await fetch(address + '../server.py')).status, 404);
assert.equal((await fetch(address + 'server.py')).status, 404);
assert.match(await (await fetch(address)).text(), /Anvil playground/);
console.log(`ok: ${examples.length} examples, panics, limits, errors`);
process.exit(0);
