// Minimal WebAssembly embedder for Anvil's cross-compilation tests.
//
// Anvil compiled for wasm32-unknown-unknown is freestanding: there is no libc
// and no _start, so `extern` declarations arrive as imports and the embedder
// calls an exported `main` itself (D-0019). This host supplies just `putchar`
// and mirrors POSIX process behavior: stdout goes to stdout, and the exit code
// is main's return value masked to 8 bits, so the same expectations can be
// checked against a native run.
//
// Usage: node wasm_host.mjs <module.wasm>

import { readFileSync } from 'fs';

const modulePath = process.argv[2];
if (!modulePath) {
    console.error('usage: node wasm_host.mjs <module.wasm>');
    process.exit(2);
}

const chunks = [];

const imports = {
    env: {
        putchar(c) {
            chunks.push(c & 0xff);
            return c;
        },
    },
};

let instance;
try {
    ({ instance } = await WebAssembly.instantiate(readFileSync(modulePath), imports));
} catch (err) {
    // A missing import here means the module needs something this host does
    // not provide — worth reporting precisely rather than as a crash.
    console.error(`wasm instantiation failed: ${err.message}`);
    process.exit(2);
}

if (typeof instance.exports.main !== 'function') {
    console.error("wasm module does not export 'main'");
    process.exit(2);
}

const returned = instance.exports.main();
process.stdout.write(Buffer.from(chunks));
process.exit(returned & 0xff);
