// Which anvil-lsp the extension starts. Usage: node test/find_server_test.mjs

import assert from 'assert/strict';
import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';
import { createRequire } from 'module';

const { findServer } = createRequire(import.meta.url)('../out/findServer.js');
const name = process.platform === 'win32' ? 'anvil-lsp.exe' : 'anvil-lsp';
const root = fs.mkdtempSync(path.join(os.tmpdir(), 'anvil-find-'));

function install(...parts) {
    const directory = path.join(root, ...parts);
    fs.mkdirSync(directory, { recursive: true });
    fs.writeFileSync(path.join(directory, name), '');
    return path.join(directory, name);
}

try {
    const built = install('checkout', 'build', 'compiler');
    const installed = install('bin');
    const checkout = path.join(root, 'checkout');
    const searchPath = [path.join(root, 'missing'), path.join(root, 'bin')].join(path.delimiter);

    assert.equal(findServer('', [checkout], searchPath), built);
    assert.equal(findServer('', [root], searchPath), installed);
    assert.equal(findServer('', [], ''), undefined);
    assert.equal(findServer(installed, [checkout], ''), installed);
    assert.equal(
        findServer(`\${workspaceFolder}/build/compiler/${name}`, [checkout], ''),
        `${checkout}/build/compiler/${name}`
    );
    // A wrong setting is reported rather than quietly replaced by something else.
    assert.equal(findServer(path.join(root, 'missing'), [checkout], searchPath), undefined);
    console.log('ok: finding the server');
} finally {
    fs.rmSync(root, { recursive: true });
}
