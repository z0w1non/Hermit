'use strict';

const http = require('node:http');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { once } = require('node:events');
const { performance } = require('node:perf_hooks');
const execute = promisify(execFile);

async function compare(example, dll, hermit) {
  if (!example || !dll || !hermit) throw new Error('Provide SDK example, DLL and CLI');
  let calls = 0;
  const server = http.createServer((req, res) => {
    if (req.method !== 'GET' || req.url !== '/api/tags') { res.writeHead(404); res.end(); return; }
    calls++;
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end('{"models":[]}');
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const port = String(server.address().port);
  const rows = [];
  try {
    for (const method of ['sdk', 'cli', 'direct']) {
      const start = performance.now();
      let timings;
      if (method === 'sdk') {
        const child = execute(example, [dll, port], { timeout: 15000, windowsHide: true });
        child.child.stdin.end();
        timings = (await child).stdout.trim().split(/\r?\n/).map(Number);
      } else {
        timings = [];
        for (let i = 0; i < 4; i++) {
          const begin = performance.now();
          if (method === 'cli') {
            const child = execute(hermit, ['models', 'list', '--config', '', '--backend', 'ollama',
              '--backend-host', '127.0.0.1', '--backend-port', port], { timeout: 15000, windowsHide: true });
            child.child.stdin.end();
            if (!Array.isArray(JSON.parse((await child).stdout).models)) throw new Error('Invalid CLI response');
          } else {
            const response = await fetch(`http://127.0.0.1:${port}/api/tags`);
            if (!response.ok || !Array.isArray((await response.json()).models)) throw new Error('Invalid HTTP response');
          }
          timings.push(Math.round((performance.now() - begin) * 100) / 100);
        }
      }
      if (timings.length !== 4 || timings.some(value => !Number.isFinite(value) || value < 0)
          || calls !== (rows.length + 1) * 4) throw new Error('Unexpected call count');
      rows.push({ method, call_ms: timings, total_ms: Math.round((performance.now() - start) * 100) / 100 });
    }
    return rows;
  } finally { await new Promise(resolve => server.close(resolve)); }
}

if (require.main === module) compare(...process.argv.slice(2)).then(rows => {
  process.stdout.write(JSON.stringify(rows, null, 2) + '\n');
}).catch(error => { process.stderr.write(error.message + '\n'); process.exitCode = 1; });

module.exports = { compare };
