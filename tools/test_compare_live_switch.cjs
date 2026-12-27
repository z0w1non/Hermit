'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const http = require('node:http');
const { once } = require('node:events');
const { compare } = require('./compare_live_switch.cjs');

test('switch comparison rejects invalid targets', async () => {
  await assert.rejects(compare('hermit', 'unknown', 1234, 'model'), /Invalid arguments/);
  await assert.rejects(compare('hermit', 'ollama', 0, 'model'), /Invalid arguments/);
});

test('switch comparison exercises both shipped examples', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE || process.platform !== 'win32'
}, async () => {
  const calls = [];
  const server = http.createServer(async (req, res) => {
    let body = '';
    for await (const chunk of req) body += chunk;
    calls.push([req.method, req.url, body ? JSON.parse(body) : null]);
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify(req.url === '/api/tags' ? { models: [{ name: 'model', model: 'model', size: 1,
      digest: '0'.repeat(64), modified_at: '2026-01-01T00:00:00Z', details: {} }] }
      : req.url === '/v1/models' ? { object: 'list', data: [{ id: 'model', object: 'model' }] }
      : { choices: [{ message: { role: 'assistant', content: 'hello' } }] }));
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    for (const backend of ['ollama', 'llama-cpp']) {
      const offset = calls.length;
      const rows = await compare(process.env.HERMIT_TEST_EXECUTABLE, backend, server.address().port, 'model', 1);
      assert.equal(rows.length, 4);
      assert.equal(rows.filter(row => row.phase === 'measured').length, 2);
      const observed = calls.slice(offset);
      assert.equal(observed.length, 8);
      for (let i = 0; i < observed.length; i += 2) {
        assert.deepEqual(observed[i].slice(0, 2), ['GET', backend === 'ollama' ? '/api/tags' : '/v1/models']);
        assert.deepEqual(observed[i + 1].slice(0, 2), ['POST', '/v1/chat/completions']);
        assert.equal(observed[i + 1][2].messages[0].content, 'Reply with one short word.');
      }
    }
  } finally { await new Promise(resolve => server.close(resolve)); }
});
