'use strict';

// Compare the shipped switching examples against one isolated backend.
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { performance } = require('node:perf_hooks');
const path = require('node:path');
const direct = require('./examples/backend_switch_direct.cjs');
const execute = promisify(execFile);

async function compare(executable, backend, port, model, repetitions = 3) {
  if (!executable || !['ollama', 'llama-cpp'].includes(backend) || !/^\d+$/.test(String(port))
      || Number(port) < 1 || Number(port) > 65535 || !model
      || !Number.isInteger(repetitions) || repetitions < 1 || repetitions > 10)
    throw new Error('Invalid arguments');
  const base = `http://127.0.0.1:${port}`;
  const prompt = 'Reply with one short word.';
  const rows = [];
  for (let iteration = -1; iteration < repetitions; ++iteration) {
    for (const method of iteration % 2 ? ['direct', 'hermit-powershell'] : ['hermit-powershell', 'direct']) {
      const start = performance.now();
      let content;
      if (method === 'direct') content = await direct.run({ backend, base, model, prompt });
      else {
        const invocation = execute('pwsh', ['-NoProfile', '-File', path.join(__dirname, 'examples/backend_switch_hermit.ps1'),
          '-Hermit', executable, '-Backend', backend, '-BackendHost', '127.0.0.1', '-Port', String(port),
          '-Model', model, '-Prompt', prompt], { timeout: 120000, windowsHide: true });
        invocation.child.stdin.end();
        content = (await invocation).stdout;
      }
      if (typeof content !== 'string' || !content.trim()) throw new Error('Invalid chat response');
      rows.push({ backend, method, phase: iteration < 0 ? 'warmup' : 'measured', iteration: iteration + 1,
        elapsed_ms: Math.round((performance.now() - start) * 100) / 100 });
    }
  }
  return rows;
}

if (require.main === module) compare(...process.argv.slice(2, 5), process.argv[5]).then(rows => {
  process.stdout.write(JSON.stringify(rows, null, 2) + '\n');
}).catch(() => { process.stderr.write('Live switching comparison failed.\n'); process.exitCode = 1; });

module.exports = { compare };
