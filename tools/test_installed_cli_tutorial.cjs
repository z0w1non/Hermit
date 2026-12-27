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
    console.log('Installed CLI tutorial and document links verified.');
  } finally {
    await new Promise(resolve => server.close(resolve));
    await fs.rm(directory, { recursive: true, force: true });
  }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
