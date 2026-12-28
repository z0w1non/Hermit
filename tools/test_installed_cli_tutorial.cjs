'use strict';
const fs = require('node:fs/promises');
const path = require('node:path');
const http = require('node:http');
const { once } = require('node:events');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const execute = promisify(execFile);
const [root, executable, parent] = process.argv.slice(2);
if (!root || !executable || !parent) throw new Error('Expected installed data, executable and temporary parent');

async function main() {
  const docs = path.join(root, 'docs');
  for (const name of ['TUTORIAL.md', 'WORKFLOW_TUTORIAL.md', 'MEDIA_WORKFLOW_TUTORIAL.md', 'SPECIFICATION.md']) {
    const text = (await fs.readFile(path.join(docs, name), 'utf8')).replace(/^```[^\n]*\n[\s\S]*?^```[^\n]*/gm, '');
    for (const match of text.matchAll(/\]\(([^)]+)\)/g)) {
      const target = match[1].split('#')[0];
      if (target && !/^https?:/.test(target)) await fs.access(path.resolve(docs, target));
    }
  }
  const directory = await fs.mkdtemp(path.join(parent, 'installed-cli-'));
  const calls = [];
  const png = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aH1cAAAAASUVORK5CYII=', 'base64');
  const wav = Buffer.alloc(46);
  wav.write('RIFF'); wav.writeUInt32LE(38, 4); wav.write('WAVEfmt ', 8);
  wav.writeUInt32LE(16, 16); wav.writeUInt16LE(1, 20); wav.writeUInt16LE(1, 22);
  wav.writeUInt32LE(16000, 24); wav.writeUInt32LE(32000, 28);
  wav.writeUInt16LE(2, 32); wav.writeUInt16LE(16, 34); wav.write('data', 36); wav.writeUInt32LE(2, 40);
  let failAudio = false;
  const server = http.createServer(async (req, res) => {
    let body = '';
    for await (const chunk of req) body += chunk;
    const value = body ? JSON.parse(body) : null;
    calls.push([req.method, req.url, value]);
    if (req.url === '/api/tags') {
      res.setHeader('Content-Type', 'application/json');
      res.end(JSON.stringify({ models: [{ name: 'llama3.2', model: 'llama3.2', size: 1,
        digest: '0'.repeat(64), modified_at: '2026-01-01T00:00:00Z', details: {} }] }));
    } else if (req.url === '/api/show') {
      res.setHeader('Content-Type', 'application/json');
      res.end(JSON.stringify({ model_info: { 'general.architecture': 'fixture', 'fixture.context_length': 4096 },
        details: {}, capabilities: ['completion'] }));
    } else if (req.url === '/api/generate') {
      // Native completions uses the same endpoint for token counting and generation.
      const record = { model: 'llama3.2', created_at: '2026-01-01T00:00:00Z',
        response: 'fixture', prompt_eval_count: value.prompt.includes('fixture') ? 300 : 2,
        eval_count: 1, done: true };
      res.setHeader('Content-Type', value?.stream === false ? 'application/json' : 'application/x-ndjson');
      res.end(JSON.stringify(record) + (value?.stream === false ? '' : '\n'));
    } else if (req.url === '/v1/completions') {
      res.setHeader('Content-Type', 'application/json');
      res.end(JSON.stringify({ choices: [{ text: value.echo ? '' : 'sunset {{datetime}}' }],
        usage: { prompt_tokens: value.prompt.includes('sunset') ? 300 : 2, completion_tokens: 1, total_tokens: 3 } }));
    } else if (req.url === '/v1/models') {
      res.setHeader('Content-Type', 'application/json');
      res.end(JSON.stringify({ object: 'list', data: [{ id: 'local-model', object: 'model' },
        { id: 'served-model', object: 'model' }] }));
    } else if (req.url === '/sdapi/v1/txt2img') {
      res.setHeader('Content-Type', 'application/json');
      res.end(JSON.stringify({ images: [png.toString('base64')] }));
    } else if (req.url.startsWith('/voice?')) {
      res.writeHead(failAudio ? 503 : 200, { 'Content-Type': failAudio ? 'application/json' : 'audio/wav' });
      res.end(failAudio ? '{}' : wav);
    } else { res.writeHead(404); res.end(); }
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const connection = ['--config', '', '--backend', 'ollama', '--backend-host', '127.0.0.1',
      '--backend-port', String(server.address().port)];
    const run = async args => {
      const child = execute(executable, [...args, ...connection], { cwd: directory, timeout: 15000, windowsHide: true });
      child.child.stdin.end();
      return child;
    };
    const list = await run(['models', 'list']);
    if (!list.stdout.includes('llama3.2')) throw new Error('Installed model listing failed');
    await fs.writeFile(path.join(directory, 'prompt.txt'), 'tutorial prompt', 'utf8');
    await run(['generate', '--model', 'llama3.2', '--prompt-file', 'prompt.txt', '--iteration-count', '2', '--output-file', 'output.txt']);
    const output = await fs.readFile(path.join(directory, 'output.txt'), 'utf8');
    const generations = calls.filter(([method, url]) => method === 'POST' && url === '/api/generate');
    if (generations.length < 4 || generations.some(([, , body]) => !body.prompt.startsWith('tutorial prompt'))
        || output !== 'fixturefixture') throw new Error('Installed tutorial generation failed');
    if (process.platform === 'win32') {
      // Execute the published PowerShell blocks with the installed executable.
      // Only connection settings are supplied by the fixture wrapper.
      const media = await fs.readFile(path.join(docs, 'MEDIA_WORKFLOW_TUTORIAL.md'), 'utf8');
      const blocks = [...media.matchAll(/^```powershell\r?\n([\s\S]*?)^```/gm)].map(match => match[1]);
      if (blocks.length !== 3) throw new Error('Missing media tutorial blocks');
      const script = path.join(directory, 'tutorial.ps1');
      const wrapper = `function hermit.exe {
    $backend = $args[[Array]::IndexOf($args, '--backend') + 1]
    $connection = switch ($backend) {
        { $_ -in 'ollama', 'vllm' } { '--backend-host'; '127.0.0.1'; '--backend-port'; $env:HERMIT_TUTORIAL_PORT }
        'llama-cpp' { '--backend-host'; '127.0.0.1'; '--backend-port'; $env:HERMIT_TUTORIAL_PORT }
        'stable-diffusion-webui' { '--stable-diffusion-webui-host'; '127.0.0.1'; '--stable-diffusion-webui-port'; $env:HERMIT_TUTORIAL_PORT }
        'style-bert-vits2' { '--style-bert-vits2-host'; '127.0.0.1'; '--style-bert-vits2-port'; $env:HERMIT_TUTORIAL_PORT }
        default { throw 'Unexpected tutorial backend' }
    }
    & $env:HERMIT_TUTORIAL_EXE @args @connection
}`;
      const runBlock = async block => {
        await fs.writeFile(script, '\ufeff$ErrorActionPreference = "Stop"\n' + wrapper + '\n' + block, 'utf8');
        const child = execute('powershell.exe', ['-NoProfile', '-NonInteractive', '-File', script], {
          cwd: directory, timeout: 15000, windowsHide: true,
          env: { ...process.env, HERMIT_TUTORIAL_EXE: executable, HERMIT_TUTORIAL_PORT: String(server.address().port) }
        });
        child.child.stdin.end();
        return child;
      };
      const before = calls.length;
      failAudio = true;
      await runBlock(blocks[0]).then(() => { throw new Error('Expected audio failure'); }, error => {
        if (!error.code) throw error;
        if (!calls.at(-1)?.[1].startsWith('/voice?')) throw new Error('Media tutorial failed before audio: '
          + error.stderr + ' (routes: ' + calls.slice(before).map(call => call[1]).join(', ') + ')');
      });
      const stages = calls.slice(before).map(call => call[1].split('?')[0]);
      if (stages.at(-2) !== '/sdapi/v1/txt2img' || stages.at(-1) !== '/voice'
          || !(await fs.readFile(path.join(directory, 'scene.png'))).equals(png))
        throw new Error('Installed media tutorial did not preserve completed stages');
      const description = await fs.readFile(path.join(directory, 'description.txt'), 'utf8');
      const imageRequest = calls.at(-2)[2];
      const voiceText = new URL(calls.at(-1)[1], 'http://localhost').searchParams.get('text');
      if (!description.includes('{{datetime}}') || imageRequest.prompt !== description || voiceText !== description)
        throw new Error('Installed media tutorial changed the generated text');
      const afterFailure = calls.length;
      failAudio = false;
      await runBlock(blocks[2]);
      if (!(await fs.readFile(path.join(directory, 'scene-retry.wav'))).equals(wav)
          || calls.length !== afterFailure + 1 || !calls.at(-1)[1].startsWith('/voice?')
          || new URL(calls.at(-1)[1], 'http://localhost').searchParams.get('text') !== description.trim())
        throw new Error('Installed media tutorial recovery failed');
      await runBlock(blocks[1]);
      if (!(await fs.readFile(path.join(directory, 'scene-retry.png'))).equals(png)
          || calls.length !== afterFailure + 2) throw new Error('Installed image recovery failed');
      const workflow = await fs.readFile(path.join(docs, 'WORKFLOW_TUTORIAL.md'), 'utf8');
      const steps = [...workflow.matchAll(/^```powershell\r?\n([\s\S]*?)^```/gm)].map(match => match[1]);
      if (steps.length !== 2) throw new Error('Missing backend workflow blocks');
      const start = calls.length;
      await runBlock(steps[0]);
      const listed = calls.slice(start).map(call => call[1]);
      if (!listed.includes('/api/tags') || listed.filter(route => route === '/v1/models').length !== 2)
        throw new Error('Installed backend discovery failed');
      await runBlock(steps[1]);
      for (const [file, expected] of [['ollama.txt', 'fixture'], ['llama.txt', 'sunset {{datetime}}'],
        ['vllm.txt', 'sunset {{datetime}}']]) {
        const content = await fs.readFile(path.join(directory, file), 'utf8');
        if (!content || !content.includes(expected)) throw new Error('Installed backend generation failed: ' + file);
      }
    }
    console.log('Installed CLI tutorial and document links verified.');
  } finally {
    await new Promise(resolve => server.close(resolve));
    await fs.rm(directory, { recursive: true, force: true });
  }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
