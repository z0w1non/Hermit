'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { compare } = require('./compare_hermit_scenarios.cjs');
const direct = require('./examples/backend_switch_direct.cjs');
const http = require('node:http');
const { once } = require('node:events');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const path = require('node:path');

test('Hermit switching example checks catalog and preserves prompt', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE || process.platform !== 'win32'
}, async () => {
  const calls = [];
  let invalidChat = false;
  const server = http.createServer(async (req, res) => {
    let body = '';
    for await (const chunk of req) body += chunk;
    calls.push([req.method, req.url, body ? JSON.parse(body) : null]);
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify(req.url === '/api/tags' ? { models: [{ name: 'model', model: 'model',
      digest: '0'.repeat(64), size: 1, details: {}, modified_at: '2026-01-01T00:00:00Z' }] }
      : req.url === '/v1/models' ? { object: 'list', data: [{ id: 'model', object: 'model' }] }
      : { choices: [{ message: { role: 'assistant', content: invalidChat ? '' : 'answer' } }] }));
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const run = promisify(execFile);
    const script = path.join(__dirname, 'examples', 'backend_switch_hermit.ps1');
    const args = ['-NoProfile', '-File', script, '-Hermit', process.env.HERMIT_TEST_EXECUTABLE,
      '-Port', String(server.address().port), '-Prompt', 'hello {{datetime}}'];
    for (const backend of ['ollama', 'llama-cpp']) {
      await run('pwsh', [...args, '-Backend', backend, '-Model', 'model'], { windowsHide: true, timeout: 15000 });
    }
    await assert.rejects(run('pwsh', [...args, '-Backend', 'ollama', '-Model', 'missing'],
      { windowsHide: true, timeout: 15000 }));
    assert.deepEqual(calls.map(([method, route]) => [method, route]), [
      ['GET', '/api/tags'], ['POST', '/v1/chat/completions'], ['GET', '/v1/models'],
      ['POST', '/v1/chat/completions'], ['GET', '/api/tags']]);
    assert.equal(calls[1][2].messages[0].content, 'hello {{datetime}}');
    assert.deepEqual(calls[1][2], calls[3][2]);
    invalidChat = true;
    await assert.rejects(run('pwsh', [...args, '-Backend', 'ollama', '-Model', 'model'],
      { windowsHide: true, timeout: 15000 }));
    assert.deepEqual(calls.slice(5).map(([method, route]) => [method, route]), [
      ['GET', '/api/tags'], ['POST', '/v1/chat/completions']]);
  } finally { await new Promise(resolve => server.close(resolve)); }
});

test('direct backend switching checks catalog and sends the same prompt', async () => {
  const calls = [];
  let invalidChat = false;
  const server = http.createServer(async (req, res) => {
    let body = '';
    for await (const chunk of req) body += chunk;
    calls.push([req.method, req.url, body ? JSON.parse(body) : null]);
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify(req.url === '/api/tags' ? { models: [{ name: 'model' }] }
      : req.url === '/v1/models' ? { data: [{ id: 'model' }] }
      : { choices: [{ message: { content: invalidChat ? '' : 'answer' } }] }));
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const base = `http://127.0.0.1:${server.address().port}`;
    for (const backend of ['ollama', 'llama-cpp']) {
      assert.equal(await direct.run({ backend, base, model: 'model', prompt: 'hello' }), 'answer');
    }
    await assert.rejects(direct.run({ backend: 'ollama', base, model: 'missing', prompt: 'hello' }), /Model unavailable/);
    assert.deepEqual(calls.map(([method, route]) => [method, route]), [
      ['GET', '/api/tags'], ['POST', '/v1/chat/completions'], ['GET', '/v1/models'],
      ['POST', '/v1/chat/completions'], ['GET', '/api/tags']]);
    assert.deepEqual(calls[1][2], calls[3][2]);
    invalidChat = true;
    await assert.rejects(direct.run({ backend: 'llama-cpp', base, model: 'model', prompt: 'hello' }), /Invalid chat response/);
  } finally { await new Promise(resolve => server.close(resolve)); }
});

test('compares model discovery and chat with direct HTTP', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE
}, async () => {
  const rows = await compare(process.env.HERMIT_TEST_EXECUTABLE);
  assert.equal(rows.length, 36);
  const keys = new Set(rows.map(row => [row.backend, row.operation, row.method, row.scenario].join('/')));
  assert.equal(keys.size, rows.length);
  assert.ok(rows.every(row => row.calls === 1 && Number.isFinite(row.elapsed_ms) && row.elapsed_ms >= 0));
  const invalid = rows.filter(row => row.scenario === 'invalid-response');
  assert.equal(invalid.length, 12);
  assert.ok(invalid.every(row => !row.valid_result
    && row.transport_success === (row.method === 'direct' || row.operation === 'chat')));
});
