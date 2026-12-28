'use strict';

const assert = require('node:assert/strict');
const http = require('node:http');
const { once } = require('node:events');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const execute = promisify(execFile);
const [consumer, dll] = process.argv.slice(2);

async function main() {
    let fail = false;
    const calls = [];
    const server = http.createServer(async (request, response) => {
        let body = '';
        for await (const chunk of request) body += chunk;
        calls.push({ method: request.method, path: request.url, body: body ? JSON.parse(body) : null });
        if (fail) return response.writeHead(503).end();
        if (request.method === 'GET' && request.url === '/api/tags')
            return response.writeHead(200, { 'Content-Type': 'application/json' }).end('{"models":[]}');
        if (request.method === 'POST' && request.url === '/api/generate') {
            response.writeHead(200, { 'Content-Type': 'application/x-ndjson' });
            return response.end([
                { model: 'llama3.2', created_at: '2026-01-01T00:00:00Z', response: 'Hello', done: false },
                { model: 'llama3.2', created_at: '2026-01-01T00:00:00Z', response: '', done: true }
            ].map(JSON.stringify).join('\n') + '\n');
        }
        response.writeHead(404).end();
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    try {
        const run = mode => execute(consumer, [dll, String(server.address().port), mode],
            { timeout: 15000, windowsHide: true });
        assert.equal((await run('models')).stdout, '{"models":[]}');
        const stream = (await run('stream')).stdout.trim().split(/\r?\n/).map(JSON.parse);
        assert.equal(stream[0].response, 'Hello');
        assert.equal(stream.at(-1).done, true);
        assert.equal(calls[0].path, '/api/tags');
        assert.equal(calls[1].path, '/api/generate');
        assert.equal(calls[1].body.model, 'llama3.2');
        assert.equal(calls[1].body.stream, true);
        fail = true;
        for (const mode of ['models', 'stream']) {
            await assert.rejects(run(mode), error => error.code === 1 && /Hermit status 2, HTTP 503/.test(error.stderr));
        }
        assert.equal(calls.length, 4);
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
