'use strict';

const http = require('node:http');
const fs = require('node:fs/promises');
const path = require('node:path');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { once } = require('node:events');
const { performance } = require('node:perf_hooks');
const execute = promisify(execFile);

async function compare(example, dll, parent) {
  if (!example || !dll || !parent) throw new Error('Provide example executable, DLL and temporary parent');
  const directory = await fs.mkdtemp(path.join(parent, 'sdk-comparison-'));
  const calls = [];
  let fail = false;
  const server = http.createServer((req, res) => {
    calls.push([req.method, req.url]);
    res.writeHead(fail ? 503 : 200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify(fail ? { error: 'unavailable' } : { models: [] }));
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const port = String(server.address().port);
  const rows = [];
  try {
    const requests = path.join(directory, 'requests.jsonl');
    await fs.writeFile(requests, '{"backend":"ollama","operation":"models"}\n');
    for (const failure of [false, true]) {
      fail = failure;
      for (const method of ['sdk', 'direct']) {
        const before = calls.length;
        const start = performance.now();
        let success, output;
        if (method === 'sdk') {
          try {
            const invocation = execute(example, [dll, requests, '1', '--host', '127.0.0.1', '--port', port],
              { timeout: 10000, windowsHide: true });
            invocation.child.stdin.end();
            output = (await invocation).stdout;
            success = true;
          } catch (error) {
            if (typeof error.code !== 'number') throw error;
            success = false;
          }
        } else {
          const response = await fetch(`http://127.0.0.1:${port}/api/tags`);
          success = response.ok;
          output = await response.text();
        }
        if (success === failure || (!failure && !Array.isArray(JSON.parse(output).models))
            || JSON.stringify(calls.slice(before)) !== JSON.stringify([['GET', '/api/tags']]))
          throw new Error('SDK comparison failed');
        rows.push({ method, scenario: failure ? 'failure' : 'success', calls: 1,
          elapsed_ms: Math.round((performance.now() - start) * 100) / 100 });
      }
    }
    return rows;
  } finally {
    await new Promise(resolve => server.close(resolve));
    await fs.rm(directory, { recursive: true, force: true });
  }
}

if (require.main === module) compare(...process.argv.slice(2)).then(rows => {
  process.stdout.write(JSON.stringify(rows, null, 2) + '\n');
}).catch(error => { process.stderr.write(error.message + '\n'); process.exitCode = 1; });

module.exports = { compare };
