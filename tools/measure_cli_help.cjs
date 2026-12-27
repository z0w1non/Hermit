'use strict';

const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const executable = process.argv[2];
if (!executable) throw new Error('Provide the Hermit executable');

function help(args) {
    const result = spawnSync(executable, [...args, '--config', '', '--help'], { maxBuffer: 8 * 1024 * 1024, windowsHide: true });
    assert.equal(result.status, 0);
    assert.equal(result.stderr.length, 0);
    return result.stdout;
}

const globalHelp = help([]);
const rows = [];
for (const backend of ['ollama', 'llama-cpp', 'vllm', 'stable-diffusion-webui']) {
    const scoped = help(['generate', '--backend', backend]);
    assert.ok(scoped.includes(Buffer.from('基本例:')));
    assert.ok(!scoped.includes(Buffer.from('Hermit comfyui request')));
    rows.push({ backend, global_bytes: globalHelp.length, scoped_bytes: scoped.length,
        scoped_lines: scoped.toString('utf8').split('\n').length - 1 });
}
process.stdout.write(JSON.stringify(rows, null, 2) + '\n');
