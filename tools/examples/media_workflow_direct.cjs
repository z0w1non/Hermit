'use strict';

// Direct HTTP baseline for llama.cpp, Stable Diffusion WebUI and Style-Bert-VITS2.
const fs = require('node:fs/promises');
const path = require('node:path');
const http = require('node:http');
const https = require('node:https');

async function requireNewFiles(files) {
  const names = files.map(file => {
    const resolved = path.resolve(file);
    return process.platform === 'win32' ? resolved.toLowerCase() : resolved;
  });
  if (new Set(names).size !== names.length) throw new Error('Output paths must differ');
  for (const file of files) {
    try {
      await fs.lstat(file);
    } catch (error) {
      if (error.code === 'ENOENT') continue;
      throw error;
    }
    throw new Error('Output already exists');
  }
}

async function requireResponse(url, options) {
  // Image generation can take longer than the default fetch header timeout.
  const response = await new Promise((resolve, reject) => {
    const target = new URL(url);
    const transport = target.protocol === 'https:' ? https : target.protocol === 'http:' ? http : null;
    if (!transport) { reject(new Error('Unsupported URL')); return; }
    const request = transport.request(target, options || {}, incoming => {
      const chunks = [];
      let size = 0;
      incoming.on('data', chunk => {
        size += chunk.length;
        if (size > 128 * 1024 * 1024) incoming.destroy(new Error('Response too large'));
        else chunks.push(chunk);
      });
      incoming.on('error', reject);
      incoming.on('end', () => {
        const bytes = Buffer.concat(chunks);
        resolve({ ok: incoming.statusCode >= 200 && incoming.statusCode < 300, status: incoming.statusCode,
          json: async () => JSON.parse(bytes.toString('utf8')), arrayBuffer: async () => bytes });
      });
    });
    request.setTimeout(900000, () => request.destroy(new Error('HTTP timeout')));
    request.on('error', reject);
    request.end(options?.body);
  });
  if (!response.ok) throw new Error(`HTTP ${response.status}`);
  return response;
}

async function describe(base, model, prompt) {
  const response = await requireResponse(base + '/v1/chat/completions', {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ model, messages: [{ role: 'user', content: prompt }], stream: false })
  });
  const text = (await response.json()).choices?.[0]?.message?.content;
  if (typeof text !== 'string' || !text.trim()) throw new Error('Invalid text response');
  return text;
}

async function image(base, text, output, settings = {}) {
  const response = await requireResponse(base + '/sdapi/v1/txt2img', {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ prompt: text, negative_prompt: 'none', ...settings })
  });
  const encoded = (await response.json()).images?.[0];
  if (typeof encoded !== 'string' || !encoded.length || Buffer.from(encoded, 'base64').toString('base64') !== encoded)
    throw new Error('Invalid image response');
  const bytes = Buffer.from(encoded, 'base64');
  if (!bytes.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10])))
    throw new Error('Invalid PNG response');
  await fs.writeFile(output, bytes, { flag: 'wx' });
}

async function audio(base, text, output) {
  const response = await requireResponse(base + '/voice?' + new URLSearchParams({ text }), { method: 'POST' });
  const bytes = Buffer.from(await response.arrayBuffer());
  if (bytes.length < 12 || bytes.toString('ascii', 0, 4) !== 'RIFF' || bytes.toString('ascii', 8, 12) !== 'WAVE')
    throw new Error('Invalid WAV response');
  await fs.writeFile(output, bytes, { flag: 'wx' });
}

if (require.main === module) {
  const [command, ...args] = process.argv.slice(2);
  const valid = command === 'generate' && args.length === 8 || ['image', 'audio'].includes(command) && args.length === 3;
  if (!valid || !args.every(Boolean)) {
    process.stderr.write('Usage: node media_workflow_direct.cjs generate <llama-url> <diffusion-url> <voice-url> <model> <prompt> <text-file> <image-file> <audio-file>\n'
      + '       node media_workflow_direct.cjs audio <voice-url> <text-file> <audio-file>\n');
    process.stderr.write('       node media_workflow_direct.cjs image <diffusion-url> <text-file> <image-file>\n');
    process.exitCode = 2;
  } else {
    (async () => {
      if (command === 'audio' || command === 'image') {
        const [base, textFile, output] = args;
        await requireNewFiles([output]);
        const text = await fs.readFile(textFile, 'utf8');
        if (!text.trim()) throw new Error('Empty text response');
        await (command === 'audio' ? audio : image)(base, text, output);
      } else {
        const [llama, diffusion, voice, model, prompt, textFile, imageFile, audioFile] = args;
        await requireNewFiles([textFile, imageFile, audioFile]);
        const text = await describe(llama, model, prompt);
        await fs.writeFile(textFile, text, { flag: 'wx' });
        await image(diffusion, text, imageFile);
        await audio(voice, text, audioFile);
      }
    })().catch(() => { process.stderr.write('Workflow failed; inspect saved outputs before retrying.\n'); process.exitCode = 1; });
  }
}

module.exports = { describe, image, audio };
