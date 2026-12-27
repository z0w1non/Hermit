'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const http = require('node:http');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { once } = require('node:events');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const execute = promisify(execFile);

test('direct workflow resumes audio without regenerating the image', async () => {
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'hermit-workflow-test-'));
  const calls = [];
  const audioTexts = [];
  let failAudio = true;
  const wav = Buffer.from('RIFF0000WAVE');
  const png = Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]);
  const server = http.createServer(async (req, res) => {
    calls.push(req.method + ' ' + req.url.split('?')[0]);
    for await (const chunk of req) void chunk;
    if (req.url === '/v1/chat/completions') res.end(JSON.stringify({ choices: [{ message: { content: 'sunset' } }] }));
    else if (req.url === '/sdapi/v1/txt2img') res.end(JSON.stringify({ images: [png.toString('base64')] }));
    else if (req.url.startsWith('/voice?')) {
      audioTexts.push(new URL(req.url, 'http://localhost').searchParams.get('text'));
      res.statusCode = failAudio ? 503 : 200; res.end(wav);
    }
    else { res.statusCode = 404; res.end(); }
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const base = 'http://127.0.0.1:' + server.address().port;
    const script = path.join(__dirname, 'examples', 'media_workflow_direct.cjs');
    const image = path.join(directory, 'image.png'), audio = path.join(directory, 'audio.wav');
    const description = path.join(directory, 'description.txt');
    await assert.rejects(execute(process.execPath, [script, 'generate', base, base, base, 'model', 'prompt', description, image, audio]));
    assert.deepEqual(await fs.readFile(image), png);
    await assert.rejects(fs.stat(audio));
    assert.equal(await fs.readFile(description, 'utf8'), 'sunset');
    await fs.writeFile(description, '  sunset {{datetime}}\n');
    failAudio = false;
    await execute(process.execPath, [script, 'audio', base, description, audio]);
    assert.deepEqual(audioTexts, ['sunset', '  sunset {{datetime}}\n']);
    assert.deepEqual(await fs.readFile(audio), wav);
    await assert.rejects(execute(process.execPath, [script, 'audio', base, description, audio]));
    assert.deepEqual(calls.slice(0, 4), ['POST /v1/chat/completions', 'POST /sdapi/v1/txt2img', 'POST /voice', 'POST /voice']);
    assert.deepEqual(await fs.readFile(audio), wav);
  } finally {
    await new Promise(resolve => server.close(resolve));
    await fs.rm(directory, { recursive: true, force: true });
  }
});

test('direct workflow rejects incomplete and invalid responses without creating output', async () => {
  const directory = await fs.mkdtemp(path.join(os.tmpdir(), 'hermit-workflow-test-'));
  const { image, audio, describe } = require('./examples/media_workflow_direct.cjs');
  let mode = 'truncated';
  const server = http.createServer((req, res) => {
    req.resume();
    if (mode === 'truncated') {
      res.writeHead(200, { 'Content-Length': '100' });
      res.write('partial');
      res.destroy();
    } else if (mode === 'json') res.end('{');
    else if (mode === 'image') res.end(JSON.stringify({ images: [Buffer.from('not a PNG').toString('base64')] }));
    else res.end('not a WAV');
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const base = 'http://127.0.0.1:' + server.address().port;
  const output = path.join(directory, 'output');
  try {
    await assert.rejects(image(base, 'text', output));
    mode = 'json';
    await assert.rejects(describe(base, 'model', 'prompt'));
    mode = 'image';
    await assert.rejects(image(base, 'text', output), /Invalid PNG response/);
    mode = 'audio';
    await assert.rejects(audio(base, 'text', output), /Invalid WAV response/);
    await assert.rejects(fs.stat(output), { code: 'ENOENT' });
  } finally {
    await new Promise(resolve => server.close(resolve));
    await fs.rm(directory, { recursive: true, force: true });
  }
});
