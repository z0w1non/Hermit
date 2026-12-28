'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { compare } = require('./compare_media_workflow.cjs');
const { compare: compareLive } = require('./compare_live_media.cjs');
const http = require('node:http');
const { once } = require('node:events');

test('live media comparison alternates runs and bounds shared inputs', {
  skip: process.platform !== 'win32' || !process.env.HERMIT_TEST_EXECUTABLE || !process.env.HERMIT_TEST_TEMP_DIRECTORY
}, async () => {
  const calls = [];
  const png = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aH1cAAAAASUVORK5CYII=', 'base64');
  const wav = Buffer.alloc(46);
  wav.write('RIFF'); wav.writeUInt32LE(38, 4); wav.write('WAVEfmt ', 8);
  wav.writeUInt32LE(16, 16); wav.writeUInt16LE(1, 20); wav.writeUInt16LE(1, 22);
  wav.writeUInt32LE(16000, 24); wav.writeUInt32LE(32000, 28); wav.writeUInt16LE(2, 32);
  wav.writeUInt16LE(16, 34); wav.write('data', 36); wav.writeUInt32LE(2, 40);
  const description = 'a'.repeat(99) + '\uD83D\uDE00tail';
  const server = http.createServer(async (req, res) => {
    const chunks = [];
    for await (const chunk of req) chunks.push(chunk);
    const body = Buffer.concat(chunks).toString();
    const url = new URL(req.url, 'http://localhost');
    if (url.pathname === '/v1/chat/completions') {
      calls.push(['text']);
      res.end(JSON.stringify({ choices: [{ index: 0, message: { role: 'assistant', content: description }, finish_reason: 'stop' }] }));
    } else if (url.pathname === '/sdapi/v1/txt2img') {
      calls.push(['image', JSON.parse(body).prompt]);
      res.end(JSON.stringify({ images: [png.toString('base64')] }));
    } else if (url.pathname === '/voice') {
      calls.push(['audio', url.searchParams.get('text')]);
      res.writeHead(200, { 'Content-Type': 'audio/wav' }); res.end(wav);
    } else { res.writeHead(404); res.end(); }
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const port = String(server.address().port);
    const rows = await compareLive(process.env.HERMIT_TEST_EXECUTABLE, port, port, port, 'fixture',
      process.env.HERMIT_TEST_TEMP_DIRECTORY, 1);
    assert.deepEqual(rows.map(({ method, phase }) => [method, phase]), [
      ['hermit-powershell', 'warmup'], ['direct', 'warmup'], ['direct', 'measured'], ['hermit-powershell', 'measured']
    ]);
    assert.deepEqual(calls, Array.from({ length: 4 }, () => [
      ['text'], ['image', 'a'.repeat(99)], ['audio', 'a'.repeat(99)]
    ]).flat());
    assert.ok(rows.every(row => row.text_bytes === 99 && row.image_bytes === png.length
      && row.audio_bytes === wav.length && row.elapsed_ms >= 0));
  } finally { await new Promise(resolve => server.close(resolve)); }
});

test('recovers media workflow without repeating successful steps', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE || !process.env.HERMIT_TEST_TEMP_DIRECTORY
}, async () => {
  const rows = await compare(process.env.HERMIT_TEST_EXECUTABLE, process.env.HERMIT_TEST_TEMP_DIRECTORY);
  assert.deepEqual(rows.map(row => row.method), process.platform === 'win32'
    ? ['hermit', 'direct', 'hermit-powershell'] : ['hermit', 'direct']);
  assert.ok(rows.every(row => row.text_calls === 1 && row.image_calls === 1
    && row.audio_calls === 2 && row.recovered_without_image_retry
    && Number.isFinite(row.recovery_ms) && row.recovery_ms >= 0));
});
