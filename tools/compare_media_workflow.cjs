'use strict';

const http = require('node:http');
const fs = require('node:fs/promises');
const path = require('node:path');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { once } = require('node:events');
const { performance } = require('node:perf_hooks');
const execute = promisify(execFile);
// Generated text remains data even when it contains template syntax.
let description = ' sunset {{datetime}}\nsecond line ';
const direct = require('./examples/media_workflow_direct.cjs');

// Fixed synthetic media are sufficient to test transport and file handoff.
const png = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aH1cAAAAASUVORK5CYII=', 'base64');
const wav = Buffer.alloc(46);
wav.write('RIFF', 0); wav.writeUInt32LE(38, 4); wav.write('WAVEfmt ', 8);
wav.writeUInt32LE(16, 16); wav.writeUInt16LE(1, 20); wav.writeUInt16LE(1, 22);
wav.writeUInt32LE(16000, 24); wav.writeUInt32LE(32000, 28);
wav.writeUInt16LE(2, 32); wav.writeUInt16LE(16, 34);
wav.write('data', 36); wav.writeUInt32LE(2, 40);

async function compare(executable, parent) {
  if (!executable || !parent) throw new Error('Provide executable and temporary parent directory');
  const dir = await fs.mkdtemp(path.join(parent, 'media-comparison-'));
  const calls = [];
  let failAudio = false;
  const server = http.createServer(async (req, res) => {
    const url = new URL(req.url, 'http://localhost');
    calls.push(['request', req.method, url.pathname]);
    let body = '';
    for await (const chunk of req) body += chunk;
    if (url.pathname === '/v1/chat/completions' && req.method === 'POST') {
      const content = JSON.parse(body).messages[0].content;
      calls[calls.length - 1] = ['text', Array.isArray(content) ? content.map(part => part.text).join('') : content];
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({ choices: [{ index: 0, message: { role: 'assistant', content: description }, finish_reason: 'stop' }] }));
    } else if (url.pathname === '/sdapi/v1/txt2img' && req.method === 'POST') {
      calls[calls.length - 1] = ['image', JSON.parse(body).prompt];
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({ images: [png.toString('base64')] }));
    } else if (url.pathname === '/voice' && req.method === 'POST') {
      calls[calls.length - 1] = ['audio', url.searchParams.get('text')];
      res.writeHead(failAudio ? 503 : 200, { 'Content-Type': failAudio ? 'application/json' : 'audio/wav' });
      res.end(failAudio ? '{}' : wav);
    } else { res.writeHead(404); res.end(); }
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const port = String(server.address().port);
  const rows = [];
  try {
    for (const method of ['hermit', 'direct']) {
      const image = path.join(dir, method + '.png');
      const audio = path.join(dir, method + '.wav');
      const start = performance.now();
      const offset = calls.length;
      const textBody = { model: 'fixture', messages: [{ role: 'user', content: 'describe a landscape' }], stream: false };
      let text;
      if (method === 'hermit') {
        const invocation = execute(executable, ['chat-completions', 'create', '--config', '', '--backend', 'llama-cpp',
          '--backend-host', '127.0.0.1', '--backend-port', port, '--request-json', JSON.stringify(textBody)],
        { timeout: 10000, windowsHide: true });
        invocation.child.stdin.end();
        text = JSON.parse((await invocation).stdout).choices[0].message.content;
      } else {
        text = await direct.describe(`http://127.0.0.1:${port}`, textBody.model, textBody.messages[0].content);
      }
      if (text !== description) throw new Error('Text mismatch');
      const run = async kind => {
        if (method === 'hermit') {
          const args = kind === 'image'
            ? ['--backend', 'stable-diffusion-webui', '--stable-diffusion-webui-host', '127.0.0.1',
              '--stable-diffusion-webui-port', port, '--stable-diffusion-webui-prompt', text,
              '--stable-diffusion-webui-negative-prompt', 'none',
              '--stable-diffusion-webui-output-file', image]
            : ['--backend', 'style-bert-vits2', '--style-bert-vits2-host', '127.0.0.1',
              '--style-bert-vits2-port', port, '--style-bert-vits2-text', text,
              '--style-bert-vits2-output-file', audio];
          try {
            const invocation = execute(executable, ['generate', '--config', '', '--macros-enabled', 'false', ...args], { timeout: 10000, windowsHide: true });
            invocation.child.stdin.end();
            await invocation;
          }
          catch (error) {
            if (typeof error.code === 'number') {
              if (kind === 'image') throw new Error('Image CLI failed');
              if (!failAudio) throw new Error('Audio CLI failed');
              return false;
            }
            throw new Error('CLI launch or timeout');
          }
        } else {
          const base = `http://127.0.0.1:${port}`;
          try {
            if (kind === 'image') await direct.image(base, text, image);
            else await direct.audio(base, text, audio);
          } catch (error) {
            if (kind === 'audio' && failAudio && error.message === 'HTTP 503') return false;
            throw error;
          }
        }
        return true;
      };
      failAudio = true;
      if (!await run('image')) throw new Error('Image failed: ' + JSON.stringify(calls.slice(offset)));
      if (await run('audio')) throw new Error('Audio failure was not detected');
      const recoveryStart = performance.now();
      if (!(await fs.readFile(image)).equals(png)) throw new Error('Image mismatch');
      failAudio = false;
      if (!await run('audio')) throw new Error('Audio retry failed');
      if (!(await fs.readFile(audio)).equals(wav)) throw new Error('Audio bytes differ');
      const observed = calls.slice(offset);
      if (JSON.stringify(observed) !== JSON.stringify([['text', 'describe a landscape'], ['image', description], ['audio', description], ['audio', description]]))
        throw new Error('Unexpected request sequence');
      rows.push({ method, text_calls: observed.filter(([kind]) => kind === 'text').length,
        image_calls: observed.filter(([kind]) => kind === 'image').length,
        audio_calls: observed.filter(([kind]) => kind === 'audio').length,
        recovered_without_image_retry: true, recovery_ms: Math.round((performance.now() - recoveryStart) * 100) / 100,
        elapsed_ms: Math.round((performance.now() - start) * 100) / 100 });
    }
    if (process.platform === 'win32') {
      const script = path.join(__dirname, 'examples', 'media_workflow_hermit.ps1');
      const text = path.join(dir, 'script.txt'), image = path.join(dir, 'script.png'), audio = path.join(dir, 'script.wav');
      const args = ['-NoProfile', '-File', script, '-Hermit', executable, '-LlamaPort', port,
        '-DiffusionPort', port, '-VoicePort', port, '-TextFile', text, '-ImageFile', image,
        '-AudioFile', audio, '-Model', 'fixture', '-Prompt', 'describe a landscape'];
      const offset = calls.length;
      failAudio = true;
      const runScript = async parameters => {
        const invocation = execute('pwsh', parameters, { timeout: 15000, windowsHide: true });
        invocation.child.stdin.end();
        return invocation;
      };
      let failure;
      try { await runScript([...args, '-Command', 'generate']);
        throw new Error('Expected audio failure');
      } catch (error) { if (typeof error.code !== 'number') throw error; failure = error; }
      if (!calls.slice(offset).some(call => call[0] === 'image'))
        throw new Error('Script failed before image: ' + failure?.stderr);
      const savedText = await fs.readFile(text, 'utf8');
      if (savedText !== description || !(await fs.readFile(image)).equals(png))
        throw new Error('Script did not preserve completed outputs');
      failAudio = false;
      const recoveryStart = performance.now();
      await runScript(['-NoProfile', '-File', script, '-Hermit', executable, '-VoicePort', port,
        '-TextFile', text, '-AudioFile', audio, '-Command', 'audio']);
      if (!(await fs.readFile(audio)).equals(wav) || JSON.stringify(calls.slice(offset)) !==
        JSON.stringify([['text', 'describe a landscape'], ['image', savedText], ['audio', savedText], ['audio', savedText]]))
        throw new Error('Script recovery mismatch: ' + JSON.stringify(calls.slice(offset)));
      const observed = calls.slice(offset);
      rows.push({ method: 'hermit-powershell', text_calls: observed.filter(([kind]) => kind === 'text').length,
        image_calls: observed.filter(([kind]) => kind === 'image').length,
        audio_calls: observed.filter(([kind]) => kind === 'audio').length,
        recovered_without_image_retry: true, recovery_ms: Math.round((performance.now() - recoveryStart) * 100) / 100 });
      const original = description;
      try {
        description = 'a'.repeat(99) + '\uD83D\uDE00' + 'tail';
        const boundedText = path.join(dir, 'bounded.txt');
        await runScript(['-NoProfile', '-File', script, '-Hermit', executable, '-LlamaPort', port,
          '-DiffusionPort', port, '-VoicePort', port, '-MaxDescriptionLength', '100', '-TextFile', boundedText,
          '-ImageFile', path.join(dir, 'bounded.png'), '-AudioFile', path.join(dir, 'bounded.wav'),
          '-Model', 'fixture', '-Prompt', 'describe a landscape', '-Command', 'generate']);
        if (await fs.readFile(boundedText, 'utf8') !== 'a'.repeat(99))
          throw new Error('Description file boundary mismatch');
        if (JSON.stringify(calls.slice(-2)) !== JSON.stringify([['image', 'a'.repeat(99)], ['audio', 'a'.repeat(99)]]))
          throw new Error('Description wire boundary mismatch');
      } finally { description = original; }
    }
    return rows;
  } finally {
    await new Promise(resolve => server.close(resolve));
    await fs.rm(dir, { recursive: true, force: true });
  }
}

if (require.main === module) compare(process.argv[2], process.argv[3]).then(rows => {
  process.stdout.write(JSON.stringify(rows, null, 2) + '\n');
}).catch(error => { process.stderr.write(error.message + '\n'); process.exitCode = 1; });

module.exports = { compare };
