'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { streamContent, compare, firstContentObserver } = require('./compare_live_chat.cjs');
const http = require('node:http');
const { once } = require('node:events');
const { spawn } = require('node:child_process');

const frame = (delta, finish = null) => 'data: ' + JSON.stringify({
  choices: [{ index: 0, delta, finish_reason: finish }]
}) + '\n\n';
const stream = frame({ role: 'assistant' }) + frame({ content: 'hello' }) + frame({}, 'stop') + 'data: [DONE]\n\n';

test('chat stream requires content, finish and terminal marker', () => {
  assert.equal(streamContent(stream.replace(/\n/g, '\r\n')), 'hello');
  for (const invalid of [stream.replace('data: [DONE]\n\n', ''), frame({ content: 'hello' }) + 'data: [DONE]\n\n',
    frame({}, 'stop') + 'data: [DONE]\n\n', stream + frame({ content: 'late' }), 'data: {bad}\n\n'])
    assert.throws(() => streamContent(invalid));
});

test('first content timing handles fragmented UTF-8 and ignores role-only frames', () => {
  let now = 100;
  const observer = firstContentObserver(100, () => now);
  observer.push(Buffer.from(frame({ role: 'assistant' })));
  assert.equal(observer.finish(), null);
  const bytes = Buffer.from(frame({ content: '夕' }));
  now = 125;
  for (const byte of bytes) observer.push(Buffer.from([byte]));
  now = 200;
  observer.push(Buffer.from(frame({}, 'stop') + 'data: [DONE]\n\n'));
  assert.equal(observer.finish(), 25);
});

test('live comparison exercises both stream clients with the same request', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE
}, async () => {
  const bodies = [];
  const server = http.createServer(async (req, res) => {
    let body = '';
    for await (const chunk of req) body += chunk;
    bodies.push(JSON.parse(body));
    res.writeHead(200, { 'Content-Type': 'text/event-stream' });
    res.end(stream);
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const rows = await compare(process.env.HERMIT_TEST_EXECUTABLE, 'ollama', String(server.address().port), 'fixture', 1, true);
    assert.equal(rows.length, 4);
    assert.ok(rows.every(row => row.stream && Number.isFinite(row.first_content_ms)
      && row.first_content_ms >= 0 && row.first_content_ms <= row.elapsed_ms + 1));
    assert.equal(bodies.length, 4);
    assert.ok(bodies.every(body => body.stream && body.reasoning_effort === 'none'));
  } finally {
    await new Promise(resolve => server.close(resolve));
  }
});

test('CLI emits the first content before the server completes the stream', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE, timeout: 15000
}, async () => {
  let release, response, early = false;
  const server = http.createServer(async (req, res) => {
    for await (const chunk of req) void chunk;
    response = res;
    res.writeHead(200, { 'Content-Type': 'text/event-stream' });
    res.write(frame({ content: 'hello' }));
    await new Promise(resolve => { release = resolve; });
    res.end(frame({}, 'stop') + 'data: [DONE]\n\n');
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const body = { model: 'fixture', messages: [{ role: 'user', content: 'hello' }], stream: true };
  const child = spawn(process.env.HERMIT_TEST_EXECUTABLE, ['chat-completions', 'create', '--config', '',
    '--backend', 'ollama', '--backend-host', '127.0.0.1', '--backend-port', String(server.address().port),
    '--request-json', JSON.stringify(body)], { windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
  let output = '';
  const timer = setTimeout(() => { release?.(); if (child.exitCode === null) child.kill(); }, 5000);
  child.stdout.on('data', bytes => {
    output += bytes.toString();
    if (!early && output.includes('hello') && response && !response.writableEnded) {
      early = true;
      release?.();
    }
  });
  child.stderr.resume();
  try {
    const [code] = await once(child, 'close');
    assert.equal(code, 0);
    assert.ok(early, 'first content must be visible before the terminal frame');
    assert.equal(streamContent(output), 'hello');
  } finally {
    clearTimeout(timer);
    release?.();
    if (child.exitCode === null) child.kill();
    await new Promise(resolve => server.close(resolve));
  }
});

test('CLI reports a truncated SSE stream after forwarding partial content', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE, timeout: 15000
}, async () => {
  const server = http.createServer(async (req, res) => {
    for await (const chunk of req) void chunk;
    res.writeHead(200, { 'Content-Type': 'text/event-stream' });
    res.end(frame({ content: 'hello' }));
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const body = { model: 'fixture', messages: [{ role: 'user', content: 'hello' }], stream: true };
  const child = spawn(process.env.HERMIT_TEST_EXECUTABLE, ['chat-completions', 'create', '--config', '',
    '--backend', 'ollama', '--backend-host', '127.0.0.1', '--backend-port', String(server.address().port),
    '--request-json', JSON.stringify(body)], { windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
  let output = '', diagnostic = '';
  child.stdout.on('data', bytes => { output += bytes.toString(); });
  child.stderr.on('data', bytes => { diagnostic += bytes.toString(); });
  try {
    const [code] = await once(child, 'close');
    assert.equal(code, 1);
    assert.ok(output.includes('hello'));
    assert.ok(diagnostic.includes('runtime error'));
    assert.throws(() => streamContent(output));
  } finally {
    if (child.exitCode === null) child.kill();
    await new Promise(resolve => server.close(resolve));
  }
});
