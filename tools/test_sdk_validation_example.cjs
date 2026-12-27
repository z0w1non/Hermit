'use strict';

const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const path = require('node:path');

const example = process.argv[2];
if (!example) throw new Error('Provide the installed validation example');
function run(input) {
    return spawnSync(process.execPath, [path.resolve(example)], { input, encoding: 'utf8' });
}
const accepted = run('{"backend":"ollama","operation":"models"}');
assert.equal(accepted.status, 0);
const route = JSON.parse(accepted.stdout);
assert.equal(route.backend, 'ollama');
assert.equal(route.operation, 'models');
assert.equal(typeof route.retry_advice, 'string');
const action = run('{"backend":"vllm","operation":"lora","action":"load","body":{"lora_name":"fixture","lora_path":"fixture"}}');
assert.equal(action.status, 0);
const selected = JSON.parse(action.stdout);
assert.equal(selected.effects, 'may_change_server_state');
assert.equal(selected.retry_advice, 'inspect_state_before_retry');
const rejected = run('{"backend":"ollama","operation":"unknown"}');
assert.equal(rejected.status, 1);
assert.equal(rejected.stdout, '');
for (const input of ['{', '{"backend":"ollama","backend":"ollama","operation":"models"}']) {
    const malformed = run(input);
    assert.equal(malformed.status, 2);
    assert.equal(malformed.stdout, '');
}
