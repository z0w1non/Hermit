'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const http = require('node:http');
const path = require('node:path');
const { once } = require('node:events');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const execute = promisify(execFile);
const [root, consumer, dll, parent] = process.argv.slice(2);
if (!root || !consumer || !dll || !parent) throw new Error('Missing package test arguments');

async function main() {
    const guide = await fs.readFile(path.join(root, 'SDK_GUIDE.md'), 'utf8');
    const powershell = [...guide.matchAll(/^```powershell\r?\n([\s\S]*?)^```/gm)].map(match => match[1]);
    const blocks = powershell.filter(block => block.includes('node examples/discover_operations.cjs') && block.includes('& $consumer'));
    assert.equal(blocks.length, 1, 'Expected one complete discovery workflow');
    const previews = powershell.filter(block => block.includes('node examples/discover_operations.cjs')
        && block.includes('node examples/validate_request.cjs') && !block.includes('& $consumer'));
    assert.equal(previews.length, 1, 'Expected one offline discovery workflow');
    const directory = await fs.mkdtemp(path.join(path.resolve(parent), 'sdk-guide-'));
    let calls = 0, fail = false;
    const server = http.createServer((request, response) => {
        ++calls;
        if (request.method !== 'GET' || request.url !== '/api/tags') {
            response.writeHead(404).end();
            return;
        }
        response.writeHead(fail ? 503 : 200, { 'Content-Type': 'application/json' });
        response.end(JSON.stringify(fail ? { error: 'fixture' } : { models: [] }));
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    try {
        const script = path.join(directory, 'workflow.ps1');
        const preview = path.join(directory, 'preview.ps1');
        await fs.writeFile(preview, [
            '$ErrorActionPreference = "Stop"', previews[0],
            'if ($LASTEXITCODE -ne 0) { exit 1 }', 'exit 0'
        ].join('\n'));
        await fs.writeFile(script, [
            '$ErrorActionPreference = "Stop"',
            '$consumer = $env:HERMIT_TEST_CONSUMER; $dll = $env:HERMIT_TEST_DLL; $port = $env:HERMIT_TEST_PORT',
            'try {', blocks[0], 'exit 0', '} catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }'
        ].join('\n'));
        const env = { ...process.env, HERMIT_TEST_CONSUMER: path.resolve(consumer),
            HERMIT_TEST_DLL: path.resolve(dll), HERMIT_TEST_PORT: String(server.address().port) };
        async function run(file = script) {
            try {
                return { code: 0, ...await execute('pwsh', ['-NoProfile', '-File', file],
                    { cwd: root, env, timeout: 30000, windowsHide: true }) };
            } catch (error) {
                if (typeof error.code !== 'number') throw error;
                return { code: error.code, stdout: error.stdout, stderr: error.stderr };
            }
        }
        const offline = await run(preview);
        assert.equal(offline.code, 0, offline.stderr);
        assert.equal(JSON.parse(offline.stdout.split(/\r?\n/)[0]).operation, 'models');
        assert.equal(calls, 0);
        const success = await run();
        assert.equal(success.code, 0, success.stderr);
        assert.ok(success.stdout.includes('{"models":[]}'));
        assert.equal(calls, 1);
        fail = true;
        const failure = await run();
        assert.equal(failure.code, 1);
        assert.match(failure.stderr, /Hermit status 2, HTTP 503/);
        assert.equal(calls, 2);
    } finally {
        await new Promise(resolve => server.close(resolve));
        await fs.rm(directory, { recursive: true, force: true });
    }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
