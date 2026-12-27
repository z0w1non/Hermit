'use strict';

const assert = require('node:assert/strict');
const http = require('node:http');
const { once } = require('node:events');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const path = require('node:path');
const execute = promisify(execFile);

async function main() {
    let status = 200;
    let body = '{"models":[{"name":"fixture"}]}';
    let calls = 0;
    const server = http.createServer((req, res) => {
        assert.equal(req.method, 'GET');
        assert.equal(req.url, '/api/tags');
        calls++;
        res.writeHead(status, { 'Content-Type': 'application/json' });
        res.end(body);
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    const run = () => execute(process.execPath, [path.join(__dirname, 'examples/list_ollama_models_direct.cjs'),
        String(server.address().port)], { timeout: 10000, windowsHide: true });
    try {
        assert.equal(JSON.parse((await run()).stdout).models[0].name, 'fixture');
        status = 503;
        await assert.rejects(run(), error => error.code === 1 && error.stderr.includes('503'));
        status = 200;
        body = '{}';
        await assert.rejects(run(), error => error.code === 1 && error.stderr.includes('Invalid model list'));
        assert.equal(calls, 3);
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
}
main().catch(() => { process.stderr.write('Direct example test failed\n'); process.exitCode = 1; });
