'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const http = require('node:http');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { state, track } = require('./track_comfy_history.cjs');

test('classifies history without inferring completion from missing data', () => {
  assert.equal(state({}, 'id'), 'pending');
  assert.equal(state({ id: {} }, 'id'), 'unknown');
  assert.equal(state({ id: { status: { status_str: 'error' } } }, 'id'), 'failed');
  assert.equal(state({ id: { status: { status_str: 'success', completed: true } } }, 'id'), 'completed');
  assert.equal(state({ id: { status: { completed: false } } }, 'id'), 'pending');
});

test('polls the same ID until completion with a bounded deadline', async () => {
  let time = 0;
  const calls = [];
  const result = await track('id', 2500, async (id, remaining) => {
    calls.push([id, remaining]);
    return calls.length === 2 ? { id: { status: { status_str: 'success', completed: true } } } : {};
  }, () => time, async ms => { time += ms; });
  assert.deepEqual(result, { status: 'completed', attempts: 2 });
  assert.deepEqual(calls, [['id', 2500], ['id', 1500]]);
});

test('reports timeout, fetch failure and invalid IDs without resubmission', async () => {
  let time = 0;
  const wait = async ms => { time += ms; };
  assert.deepEqual(await track('id', 1500, async () => ({}), () => time, wait), { status: 'timeout', attempts: 2 });
  assert.deepEqual(await track('id', 1000, async () => { throw new Error('private'); }, () => time, wait),
    { status: 'unavailable', attempts: 1 });
  await assert.rejects(track('../id', 1000, async () => ({})));
});

test('tracks the actual CLI using a read-only loopback server', { skip: !process.env.HERMIT_TEST_EXECUTABLE }, async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hermit-history-'));
  const requests = [];
  let deny = false;
  const server = http.createServer((req, res) => {
    requests.push([req.method, req.url]);
    if (deny) { res.writeHead(403); res.end(); return; }
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify(requests.length === 1 ? {} : { 'prompt-1': { status: { status_str: 'success', completed: true } } }));
  });
  try {
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    const config = path.join(dir, 'config.ini');
    fs.writeFileSync(config, 'comfyui-host=127.0.0.1\ncomfyui-port=' + server.address().port + '\n');
    const { stdout } = await promisify(execFile)(process.execPath, [
      path.join(__dirname, 'track_comfy_history.cjs'), process.env.HERMIT_TEST_EXECUTABLE, 'prompt-1', '10000', config
    ], { timeout: 15000 });
    assert.deepEqual(JSON.parse(stdout), { status: 'completed', attempts: 2 });
    assert.deepEqual(requests, [['GET', '/history/prompt-1'], ['GET', '/history/prompt-1']]);
    deny = true;
    await assert.rejects(promisify(execFile)(process.execPath, [
      path.join(__dirname, 'track_comfy_history.cjs'), process.env.HERMIT_TEST_EXECUTABLE, 'prompt-1', '10000', config
    ], { timeout: 15000 }), error => {
      assert.equal(error.code, 1);
      assert.deepEqual(JSON.parse(error.stdout), { status: 'unavailable', attempts: 1 });
      return true;
    });
    assert.deepEqual(requests[2], ['GET', '/history/prompt-1']);
  } finally {
    await new Promise(resolve => server.close(resolve));
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
