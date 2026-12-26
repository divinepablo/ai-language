// Protocol-level test for the Anvil language server: starts anvil-lsp, speaks real
// LSP to it over stdio, and checks what an editor would be told.
//
// Usage: node lsp_test.mjs [<path to anvil-lsp>]

import assert from 'assert/strict';
import { spawn } from 'child_process';
import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';
import { fileURLToPath, pathToFileURL } from 'url';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const executable = process.platform === 'win32' ? 'anvil-lsp.exe' : 'anvil-lsp';
const server = process.argv[2] ?? path.join(repo, 'build', 'compiler', executable);
if (!fs.existsSync(server)) {
    console.error(`language server not found: ${server} (build the compiler first)`);
    process.exit(2);
}

// ---------------------------------------------------------------------------
// Minimal LSP client over stdio
// ---------------------------------------------------------------------------

class LspClient {
    constructor(child) {
        this.child = child;
        this.nextId = 1;
        this.pendingResponses = new Map(); // id -> resolve
        this.notificationWaiters = []; // { method, predicate, resolve }
        this.buffer = Buffer.alloc(0);
        child.stdout.on('data', (chunk) => this.onData(chunk));
        child.stderr.on('data', (chunk) => process.stderr.write(`[server] ${chunk}`));
    }

    onData(chunk) {
        this.buffer = Buffer.concat([this.buffer, chunk]);
        for (;;) {
            const headerEnd = this.buffer.indexOf('\r\n\r\n');
            if (headerEnd < 0) return;
            const header = this.buffer.slice(0, headerEnd).toString('ascii');
            const match = header.match(/Content-Length: (\d+)/i);
            if (!match) throw new Error(`bad LSP header: ${header}`);
            const length = Number(match[1]);
            const bodyStart = headerEnd + 4;
            if (this.buffer.length < bodyStart + length) return;
            const body = this.buffer.slice(bodyStart, bodyStart + length).toString('utf8');
            this.buffer = this.buffer.slice(bodyStart + length);
            this.dispatch(JSON.parse(body));
        }
    }

    dispatch(message) {
        if (message.id !== undefined && message.method === undefined) {
            const resolve = this.pendingResponses.get(message.id);
            if (resolve) {
                this.pendingResponses.delete(message.id);
                resolve(message);
            }
            return;
        }
        if (message.method !== undefined && message.id !== undefined) {
            // Server-to-client request (e.g. client/registerCapability): accept.
            this.sendRaw({ jsonrpc: '2.0', id: message.id, result: null });
            return;
        }
        // Notification.
        for (let i = 0; i < this.notificationWaiters.length; i++) {
            const waiter = this.notificationWaiters[i];
            if (waiter.method === message.method && waiter.predicate(message.params)) {
                this.notificationWaiters.splice(i, 1);
                waiter.resolve(message.params);
                return;
            }
        }
    }

    sendRaw(message) {
        const body = JSON.stringify(message);
        this.child.stdin.write(`Content-Length: ${Buffer.byteLength(body)}\r\n\r\n${body}`);
    }

    request(method, params, timeoutMs = 10000) {
        const id = this.nextId++;
        return new Promise((resolve, reject) => {
            const timer = setTimeout(
                () => reject(new Error(`timeout waiting for response to ${method}`)),
                timeoutMs
            );
            this.pendingResponses.set(id, (message) => {
                clearTimeout(timer);
                if (message.error) reject(new Error(`${method}: ${message.error.message}`));
                else resolve(message.result);
            });
            this.sendRaw({ jsonrpc: '2.0', id, method, params });
        });
    }

    notify(method, params) {
        this.sendRaw({ jsonrpc: '2.0', method, params });
    }

    waitNotification(method, predicate, timeoutMs = 10000) {
        return new Promise((resolve, reject) => {
            const timer = setTimeout(
                () => reject(new Error(`timeout waiting for notification ${method}`)),
                timeoutMs
            );
            this.notificationWaiters.push({
                method,
                predicate,
                resolve: (params) => {
                    clearTimeout(timer);
                    resolve(params);
                },
            });
        });
    }
}

// ---------------------------------------------------------------------------
// A project on disk, and helpers that find positions by text instead of numbers
// ---------------------------------------------------------------------------

const root = fs.mkdtempSync(path.join(os.tmpdir(), 'anvil lsp ')); // a space, on purpose
const uriOf = (name) => pathToFileURL(path.join(root, name)).href;

function write(name, text) {
    fs.mkdirSync(path.dirname(path.join(root, name)), { recursive: true });
    fs.writeFileSync(path.join(root, name), text);
}

const child = spawn(server, [], { stdio: ['pipe', 'pipe', 'pipe'] });
const client = new LspClient(child);
const versions = new Map();

/// Opens or changes a document and returns the diagnostics published for it.
async function edit(name, text) {
    const uri = uriOf(name);
    const version = (versions.get(name) ?? 0) + 1;
    versions.set(name, version);
    const published = client.waitNotification(
        'textDocument/publishDiagnostics',
        (p) => p.uri === uri
    );
    if (version === 1) {
        client.notify('textDocument/didOpen', {
            textDocument: { uri, languageId: 'anvil', version, text },
        });
    } else {
        client.notify('textDocument/didChange', {
            textDocument: { uri, version },
            contentChanges: [{ text }],
        });
    }
    return (await published).diagnostics;
}

/// Splits text at the '|' that marks the cursor.
function cursor(marked) {
    const at = marked.indexOf('|');
    const before = marked.slice(0, at).split('\n');
    return {
        text: marked.slice(0, at) + marked.slice(at + 1),
        position: { line: before.length - 1, character: before.at(-1).length },
    };
}

async function ask(method, name, marked) {
    const { text, position } = cursor(marked);
    await edit(name, text);
    return client.request(`textDocument/${method}`, {
        textDocument: { uri: uriOf(name) },
        position,
    });
}

const hover = async (name, marked) =>
    (await ask('hover', name, marked))?.contents.value ?? null;

async function labels(name, marked) {
    return (await ask('completion', name, marked)).map((item) => item.label);
}

/// A program with `body` inside main.
const inMain = (body) => `module app

use std.io
use lib.shapes

LIMIT :: 64

# Where things are.
Point :: struct {
    x: i32  # across
    y: i32
}

Shape :: choice {
    Circle(radius: f64)
    Empty
}

# Adds two numbers.
add :: fn(a: i32, b: i32) -> i32 {
    return a + b
}

main :: fn() -> i32 {
    p := Point{ x: 1, y: 2 }
    q := &p
    name: str = "anvil"
${body}
    return 0
}
`;

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

async function testDiagnostics() {
    let found = await edit('broken.anv', 'module broken\nmain :: fn() {\nx := return\n}\n');
    assert.equal(found.length, 1);
    assert.equal(found[0].severity, 1);
    assert.match(found[0].message, /expected expression/);
    assert.deepEqual(found[0].range.start, { line: 2, character: 5 });

    found = await edit('broken.anv', 'module broken\nmain :: fn() {\ncount := 1\ncount := 2\n}\n');
    assert.equal(found[0].code, 'E0202');
    assert.match(found[0].message, /redeclaration.*\nhelp: /);
    const [related] = found[0].relatedInformation;
    assert.match(related.message, /previous declaration/);
    assert.equal(related.location.uri, uriOf('broken.anv'));
    assert.equal(related.location.range.start.line, 2);

    assert.deepEqual(await edit('broken.anv', 'module broken\nmain :: fn() {\n}\n'), []);

    // Columns are UTF-16 units: the emoji is two of them and four bytes.
    found = await edit(
        'broken.anv',
        'module broken\nuse std.io\nmain :: fn() {\n    io.println("é😀", nope)\n}\n'
    );
    const undeclared = found.find((d) => d.code === 'E0200');
    assert.deepEqual(undeclared.range, {
        start: { line: 3, character: 22 },
        end: { line: 3, character: 26 },
    });
}

async function testImports() {
    // Unsaved edits in one file are seen by the files that import it.
    assert.deepEqual(await edit('src/app.anv', inMain('    io.print_i64(shapes.side(2))')), []);
    const again = client.waitNotification(
        'textDocument/publishDiagnostics',
        (p) => p.uri === uriOf('src/app.anv')
    );
    await edit('src/lib/shapes.anv', 'module lib.shapes\n\npub side :: fn(n: i64) -> i64 {\n    return m\n}\n');
    const [error] = (await again).diagnostics;
    assert.match(error.message, /error in an imported module: .*'m'/);
    assert.equal(error.range.start.line, 3, 'shown on the import');
    assert.equal(error.relatedInformation[0].location.uri, uriOf('src/lib/shapes.anv'));
    await edit('src/lib/shapes.anv', shapes);

    // A file in tests/ sees the project's sources, as it does under `anvil test`.
    assert.deepEqual(
        await edit('tests/shapes_test.anv', 'module shapes_test\n\nuse lib.shapes\n\ntest_a :: fn() {\n}\n'),
        []
    );
}

async function testHover() {
    const app = (body) => hover('src/app.anv', inMain(body));
    assert.match(await app('    z := ad|d(1, 2)'), /add :: fn\(a: i32, b: i32\) -> i32\n```\n\nAdds two/);
    assert.match(await app('    |z := add(1, 2)'), /z: i32/);
    assert.match(await app('    z := p.|x'), /x: i32/);
    assert.match(await app('    z := q|^.x'), /q: \^Point/);
    assert.match(await app('    z := name.le|n'), /len: usize/);
    assert.match(await app('    z := LIM|IT'), /LIMIT :: 64 {2}# i32/);
    assert.match(await app('    z: i64 = 4|0'), /```anvil\ni64/);
    assert.match(await app('    z: Poi|nt'), /Point :: struct \{\n {4}x: i32.*[^]*Where things are/);
    assert.match(await app('    z := Shape.Cir|cle(1.0)'), /Circle\(radius: f64\)/);
    assert.match(await app('    i|o.println(name)'), /module std\.io/);
    assert.match(await app('    io.print|ln(name)'), /println :: fn\(s: str\)/);
    assert.match(await app('    z := shapes.si|de(2)'), /side :: fn[^]*of a square/);
    assert.match(
        await app('    s := Shape.Empty\n    match s {\n        Circle(r) -> {\n            z := |r\n        }\n        Empty -> {\n        }\n    }'),
        /r: f64/
    );
    assert.match(await app('    whi|le false {\n    }'), /Loops while/);
    assert.match(await hover('src/lib/shapes.anv', shapes.replace('pub', 'p|ub')), /other modules/);
    assert.equal(await app('    # whi|le'), null);
    assert.equal(await app('    io.println("whi|le")').then((t) => /Loops/.test(t)), false);
    // The rest of the file still answers while one line is broken.
    assert.match(await app('    z := add(1, 2)\n    w := |z\n    v := ('), /z: i32/);
}

async function testDefinition() {
    const go = (body) => ask('definition', 'src/app.anv', inMain(body));
    let found = await go('    z := ad|d(1, 2)');
    assert.equal(found.uri, uriOf('src/app.anv'));
    assert.deepEqual(found.range.start, { line: 19, character: 0 });
    found = await go('    z := q^.|y');
    assert.deepEqual(found.range.start, { line: 10, character: 4 });
    found = await go('    z := shapes.|side(2)');
    assert.equal(found.uri, uriOf('src/lib/shapes.anv'));
    assert.deepEqual(found.range.start, { line: 3, character: 4 });
    found = await go('    io.|println(name)');
    assert.match(found.uri, /stdlib\/std\/io\.anv$/);
    found = await go('    z: shapes.Squ|are');
    assert.equal(found.uri, uriOf('src/lib/shapes.anv'));
    assert.equal(await go('    z := 1|2'), null);

    const marks = await ask('documentHighlight', 'src/app.anv', inMain('    z := 1\n    |z = z + 1'));
    assert.equal(marks.length, 3);
}

async function testCompletion() {
    const app = (body) => labels('src/app.anv', inMain(body));
    const has = (found, ...names) => names.forEach((n) => assert.ok(found.includes(n), `${n} in ${found}`));
    const lacks = (found, ...names) => names.forEach((n) => assert.ok(!found.includes(n), n));

    let found = await app('    z := 1\n    |\n    later := 2');
    has(found, 'z', 'p', 'add', 'Point', 'LIMIT', 'io', 'shapes', 'while', 'i32', 'str');
    lacks(found, 'later', 'a', 'println', 'anvil_completion_marker');
    // Members: a value, a module, a choice, a slice; complete lines and half-typed ones.
    assert.deepEqual(await app('    p.|'), ['x', 'y']);
    assert.deepEqual(await app('    z := p.|x + 1'), ['x', 'y']);
    assert.deepEqual(await app('    if p.| {\n    }'), ['x', 'y']);
    assert.deepEqual(await app('    z := add(p.|'), ['x', 'y']);
    assert.deepEqual(await app('    z := q^.|'), ['x', 'y']);
    assert.deepEqual(await app('    z := name.|'), ['len', 'ptr']);
    assert.deepEqual(await app('    z := Shape.|'), ['Circle', 'Empty']);
    has(await app('    io.pr|'), 'println', 'print');
    has(await app('    z: shapes.|'), 'Square', 'side');
    lacks(await app('    z := shapes.|'), 'hidden');
    assert.deepEqual(await app('    # p.|'), []);
    assert.deepEqual(await app('    io.println("p.|")'), []);
    // Through a pointer, choosing a field also adds the '^'.
    const [x] = await ask('completion', 'src/app.anv', inMain('    z := q.|'));
    assert.equal(x.label, 'x');
    assert.equal(x.additionalTextEdits[0].newText, '^');
    assert.deepEqual(x.additionalTextEdits[0].range.start, { line: 27, character: 10 });
    // Imports.
    has(await labels('src/app.anv', 'module app\nuse |\n'), 'std', 'lib');
    has(await labels('src/app.anv', 'module app\nuse std.|\n'), 'io', 'mem');
}

async function testSymbolsAndFormatting() {
    const text = `${inMain('')}\ncounter: i32 = 0\n`;
    await edit('src/app.anv', text);
    const textDocument = { uri: uriOf('src/app.anv') };
    const symbols = await client.request('textDocument/documentSymbol', { textDocument });
    const summary = symbols.map((s) => `${s.name}:${s.kind}:${s.children.map((c) => c.name)}`);
    assert.deepEqual(summary, [
        'LIMIT:14:', 'Point:23:x,y', 'Shape:10:Circle,Empty', 'add:12:', 'main:12:', 'counter:13:',
    ]);

    await edit('broken.anv', 'module broken\nmain::fn(){\n}\n');
    const params = { textDocument: { uri: uriOf('broken.anv') }, options: {} };
    const [change] = await client.request('textDocument/formatting', params);
    assert.equal(change.newText, 'module broken\nmain :: fn() {\n}\n');
    assert.deepEqual(change.range.end, { line: 3, character: 0 });
    await edit('broken.anv', 'module broken\nmain::fn({\n}\n');
    assert.deepEqual(await client.request('textDocument/formatting', params), []);
}

/// Every prefix of a real program, as someone typing it from the top would produce.
async function testTyping() {
    const text = inMain('    s := Shape.Circle(2.0)\n    match s {\n        Circle(r) -> {\n        }\n        _ -> {\n        }\n    }');
    for (let end = 0; end <= text.length; end += 3) {
        const marked = `${text.slice(0, end)}|`;
        await ask('completion', 'src/app.anv', marked);
        await ask('hover', 'src/app.anv', marked);
    }
}

const shapes = `module lib.shapes

# The side of a square.
pub side :: fn(n: i64) -> i64 {
    return n
}

pub Square :: struct {
    size: i64
}

hidden :: fn() {
}
`;

async function main() {
    write('anvil.toml', '[package]\nname = "app"\nentry = "src/app.anv"\n');
    write('src/app.anv', inMain(''));
    write('src/lib/shapes.anv', shapes);

    const init = await client.request('initialize', { processId: null, capabilities: {} });
    assert.equal(init.capabilities.definitionProvider, true);
    client.notify('initialized', {});

    for (const test of [
        testDiagnostics, testImports, testHover, testDefinition, testCompletion,
        testSymbolsAndFormatting, testTyping,
    ]) {
        await test();
        console.log(`ok: ${test.name}`);
    }

    await assert.rejects(client.request('workspace/unknown', {}), /unsupported method/);
    await client.request('shutdown', null);
    client.notify('exit', null);
    const exitCode = await new Promise((resolve) => child.on('exit', resolve));
    assert.equal(exitCode, 0, 'clean shutdown');
}

const watchdog = setTimeout(() => {
    console.error('FAIL: test timed out');
    child.kill();
    process.exit(1);
}, 60000);
child.on('exit', (code, signal) => {
    if (signal) {
        console.error(`FAIL: the server was killed by ${signal}`);
        process.exit(1);
    }
});

let code = 0;
try {
    await main();
} catch (error) {
    console.error(`FAIL: ${error.stack}`);
    child.kill();
    code = 1;
}
clearTimeout(watchdog);
fs.rmSync(root, { recursive: true, force: true });
process.exit(code);
