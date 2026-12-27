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
assert.deepEqual(JSON.parse(rejected.stderr), { error: 'invalid_request', hint: 'check_backend_and_operation' });
const timeout = run('{"backend":"ollama","operation":"models","connect_timeout":0,"api_key":"fixture-secret"}');
assert.equal(timeout.status, 1);
assert.deepEqual(JSON.parse(timeout.stderr), { error: 'invalid_request', hint: 'check_connect_timeout' });
const conflict = run('{"backend":"ollama","operation":"models","body":{},"body_json":"{}"}');
assert.equal(conflict.status, 1);
assert.equal(JSON.parse(conflict.stderr).hint, 'remove_conflicting_fields');
const actionError = run('{"backend":"vllm","operation":"lora","action":"unknown"}');
assert.equal(actionError.status, 1);
assert.equal(JSON.parse(actionError.stderr).hint, 'check_action');
for (const input of ['{', '{"backend":"ollama","backend":"ollama","operation":"models"}']) {
    const malformed = run(input);
    assert.equal(malformed.status, 2);
    assert.equal(malformed.stdout, '');
}
