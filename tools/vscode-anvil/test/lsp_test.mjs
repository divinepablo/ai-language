// Protocol-level test for the Anvil language server: spawns out/server.js over
// stdio, speaks real LSP, and asserts diagnostics (via the actual anvilc),
// document symbols, completion, and hover.
//
// Usage: node test/lsp_test.mjs   (env ANVILC overrides the compiler path)

import { spawn } from 'child_process';
import { existsSync } from 'fs';
import * as path from 'path';
import { fileURLToPath, pathToFileURL } from 'url';

const here = path.dirname(fileURLToPath(import.meta.url));
const serverPath = path.join(here, '..', 'out', 'server.js');
const defaultAnvilc = path.join(
    here, '..', '..', '..', 'build', 'compiler',
    process.platform === 'win32' ? 'anvilc.exe' : 'anvilc'
);
const anvilc = process.env.ANVILC ?? defaultAnvilc;

if (!existsSync(serverPath)) {
    console.error(`server not built: ${serverPath} (run: npm run compile)`);
    process.exit(2);
}
if (!existsSync(anvilc)) {
    console.error(`anvilc not found: ${anvilc} (build the compiler, or set ANVILC)`);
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
// Scenario
// ---------------------------------------------------------------------------

function assert(condition, message) {
    if (!condition) throw new Error(`assertion failed: ${message}`);
}

const child = spawn(process.execPath, [serverPath, '--stdio'], {
    stdio: ['pipe', 'pipe', 'pipe'],
});
const client = new LspClient(child);

const brokenUri = 'file:///lsp-test/broken.anv';
const symbolsUri = 'file:///lsp-test/symbols.anv';

const brokenText = 'module t\nmain :: fn() {\nx := return\n}\n';
const fixedText = 'module t\nmain :: fn() -> i32 {\nx := 1\nreturn x\n}\n';
const symbolsText = [
    'module demo',
    '',
    'MAX :: 64',
    'counter: i32 = 0',
    '',
    'Point :: struct {',
    '    x: i32',
    '    y: i32',
    '}',
    '',
    'Shape :: choice {',
    '    Circle(radius: f64)',
    '    Empty',
    '}',
    '',
    'puts :: extern fn(s: ^u8) -> i32',
    '',
    'main :: fn() -> i32 {',
    '    return MAX',
    '}',
    '',
].join('\n');

async function main() {
    // -- initialize ---------------------------------------------------------
    // The compiler path is passed ${workspaceFolder}-relative to exercise the
    // server's variable substitution, exactly as the repo's committed
    // .vscode/settings.json does.
    const repoRoot = path.resolve(here, '..', '..', '..');
    const relativeToRoot = path.relative(repoRoot, anvilc).split(path.sep).join('/');
    const init = await client.request('initialize', {
        processId: process.pid,
        rootUri: null,
        workspaceFolders: [{ uri: pathToFileURL(repoRoot).href, name: 'anvil' }],
        capabilities: {},
        initializationOptions: {
            compilerPath: '${workspaceFolder}/' + relativeToRoot,
        },
    });
    assert(init.capabilities.hoverProvider === true, 'hoverProvider');
    assert(init.capabilities.documentSymbolProvider === true, 'documentSymbolProvider');
    assert(init.capabilities.completionProvider !== undefined, 'completionProvider');
    client.notify('initialized', {});
    console.log('ok: initialize');

    // -- diagnostics on a broken file --------------------------------------
    const diagPromise = client.waitNotification(
        'textDocument/publishDiagnostics',
        (p) => p.uri === brokenUri && p.diagnostics.length > 0
    );
    client.notify('textDocument/didOpen', {
        textDocument: { uri: brokenUri, languageId: 'anvil', version: 1, text: brokenText },
    });
    const published = await diagPromise;
    assert(published.diagnostics.length === 1, `1 diagnostic, got ${published.diagnostics.length}`);
    const diag = published.diagnostics[0];
    assert(diag.severity === 1, `severity Error, got ${diag.severity}`);
    assert(diag.message.includes('expected expression'), `message: ${diag.message}`);
    assert(diag.range.start.line === 2, `line 2 (0-based), got ${diag.range.start.line}`);
    assert(diag.range.start.character === 5, `char 5, got ${diag.range.start.character}`);
    console.log('ok: diagnostics on broken file');

    // -- notes arrive as related information ---------------------------------
    const notedUri = 'file:///lsp-test/noted.anv';
    const notedPromise = client.waitNotification(
        'textDocument/publishDiagnostics',
        (p) => p.uri === notedUri && p.diagnostics.length > 0
    );
    client.notify('textDocument/didOpen', {
        textDocument: {
            uri: notedUri,
            languageId: 'anvil',
            version: 1,
            text: 'module t\nmain :: fn() {\ncount := 1\ncount := 2\n}\n',
        },
    });
    const noted = await notedPromise;
    const redecl = noted.diagnostics[0];
    assert(redecl.message.includes('redeclaration'), `message: ${redecl.message}`);
    assert(redecl.code === 'E0202', `code: ${redecl.code}`);
    assert(redecl.message.includes('\nhelp: '), `no help line in: ${redecl.message}`);
    const related = redecl.relatedInformation;
    assert(Array.isArray(related) && related.length === 1, 'one related information entry');
    assert(
        related[0].message.includes('previous declaration'),
        `related message: ${related[0].message}`
    );
    // The buffer lives in a temp file while checking; the note must point back
    // at the document the user is editing, not that temp path.
    assert(related[0].location.uri === notedUri, `related uri: ${related[0].location.uri}`);
    assert(related[0].location.range.start.line === 2, 'related points at the first decl');
    console.log('ok: notes as related information');

    // -- diagnostics clear after a fix --------------------------------------
    const clearPromise = client.waitNotification(
        'textDocument/publishDiagnostics',
        (p) => p.uri === brokenUri && p.diagnostics.length === 0
    );
    client.notify('textDocument/didChange', {
        textDocument: { uri: brokenUri, version: 2 },
        contentChanges: [{ text: fixedText }],
    });
    await clearPromise;
    console.log('ok: diagnostics clear after fix');

    // -- document symbols ---------------------------------------------------
    client.notify('textDocument/didOpen', {
        textDocument: { uri: symbolsUri, languageId: 'anvil', version: 1, text: symbolsText },
    });
    const symbols = await client.request('textDocument/documentSymbol', {
        textDocument: { uri: symbolsUri },
    });
    const byName = new Map(symbols.map((s) => [s.name, s]));
    assert(byName.has('demo'), 'module symbol');
    assert(byName.get('MAX').kind === 14, `MAX is Constant, got ${byName.get('MAX').kind}`);
    assert(byName.get('counter').kind === 13, 'counter is Variable');
    assert(byName.get('Point').kind === 23, 'Point is Struct');
    assert(byName.get('Point').children.length === 2, 'Point has 2 fields');
    assert(byName.get('Shape').kind === 10, 'Shape is Enum');
    assert(
        byName.get('Shape').children.map((c) => c.name).join(',') === 'Circle,Empty',
        'Shape cases'
    );
    assert(byName.get('puts').kind === 12, 'puts is Function');
    assert(byName.get('main').kind === 12, 'main is Function');
    console.log('ok: document symbols');

    // -- completion ---------------------------------------------------------
    const completions = await client.request('textDocument/completion', {
        textDocument: { uri: symbolsUri },
        position: { line: 18, character: 4 },
    });
    const labels = new Set(completions.map((c) => c.label));
    assert(labels.has('choice'), 'completion has keyword choice');
    assert(labels.has('i32'), 'completion has type i32');
    assert(labels.has('counter'), 'completion has document word counter');
    const fnSnippet = completions.find((c) => c.label === 'fn' && c.insertTextFormat === 2);
    assert(fnSnippet !== undefined, 'fn snippet present');
    console.log('ok: completion');

    // -- hover --------------------------------------------------------------
    const hover = await client.request('textDocument/hover', {
        textDocument: { uri: symbolsUri },
        position: { line: 10, character: 10 }, // on 'choice'
    });
    assert(hover !== null, 'hover non-null');
    assert(hover.contents.value.includes('Tagged union'), `hover text: ${hover.contents.value}`);
    console.log('ok: hover');

    // -- shutdown -----------------------------------------------------------
    await client.request('shutdown', null);
    client.notify('exit', null);

    const exitCode = await new Promise((resolve) => child.on('exit', resolve));
    assert(exitCode === 0, `server exit code ${exitCode}`);
    console.log('ok: clean shutdown');
    console.log('\nall language server tests passed');
}

const watchdog = setTimeout(() => {
    console.error('FAIL: test timed out');
    child.kill();
    process.exit(1);
}, 60000);

main()
    .then(() => {
        clearTimeout(watchdog);
        process.exit(0);
    })
    .catch((err) => {
        console.error(`FAIL: ${err.message}`);
        clearTimeout(watchdog);
        child.kill();
        process.exit(1);
    });
