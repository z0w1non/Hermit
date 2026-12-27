'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

const example = path.resolve(process.argv[2]);
const { discover } = require(example);
const root = path.resolve(path.dirname(example), '..');
const index = JSON.parse(fs.readFileSync(path.join(root, 'contracts', 'index.json'), 'utf8'));
const lines = fs.readFileSync(path.join(root, 'examples', 'requests.jsonl'), 'utf8').trimEnd().split(/\r?\n/);

assert.deepEqual(discover().backends, [...new Set(index.routes.map(route => route.backend))].sort());
for (const backend of discover().backends) {
    assert.deepEqual(discover(backend).operations,
        index.routes.filter(route => route.backend === backend).map(route => route.operation).sort());
}
for (const route of index.routes) {
    const result = discover(route.backend, route.operation);
    assert.equal(result.request_schema.properties.backend.const, route.backend);
    assert.equal(result.request_schema.properties.operation.const, route.operation);
    assert.deepEqual(result.common_required, ['backend', 'operation']);
    assert.deepEqual(result.actions, route.actions);
    assert.equal(result.retry_advice, route.retry_advice);
    for (const line of result.example_lines) {
        const request = JSON.parse(lines[line - 1]);
        assert.equal(request.backend, route.backend);
        assert.equal(request.operation, route.operation);
    }
}
function run(...args) {
    return spawnSync(process.execPath, [example, ...args], { encoding: 'utf8' });
}
const selected = run('ollama', 'models');
assert.equal(selected.status, 0);
assert.equal(JSON.parse(selected.stdout).response, discover('ollama', 'models').response);
assert.equal(run('unknown').status, 1);
assert.equal(run('ollama', 'unknown').stdout, '');
assert.equal(run('ollama', 'models', 'unknown').status, 1);
assert.equal(run('ollama', 'models', 'extra', 'extra').status, 2);
const action = run('vllm', 'lora', 'load');
assert.equal(action.status, 0);
assert.equal(JSON.parse(action.stdout).selected_action.effects, 'may_change_server_state');
for (const route of index.routes) {
    for (const name of route.actions) {
        const selectedAction = discover(route.backend, route.operation, name).selected_action;
        assert.equal(selectedAction.effects, route.action_effects?.[name] ?? route.effects);
        assert.equal(selectedAction.retry_advice, route.action_retry_advice?.[name] ?? route.retry_advice);
        assert.equal(selectedAction.response, route.action_response_forms?.[name] ?? route.response);
    }
}

// Exercise discovery, a rejected request and a corrected request without a server.
const validate = path.join(root, 'examples', 'validate_request.cjs');
let calls = 0;
function invoke(args, input) {
    ++calls;
    return spawnSync(process.execPath, args, { input, encoding: 'utf8' });
}
const operations = JSON.parse(invoke([example, 'ollama']).stdout).operations;
assert.ok(operations.includes('models'));
const detail = JSON.parse(invoke([example, 'ollama', 'models']).stdout);
const request = { backend: detail.backend, operation: detail.operation, connect_timeout: 0 };
assert.equal(invoke([validate], JSON.stringify(request)).status, 1);
delete request.connect_timeout;
const corrected = invoke([validate], JSON.stringify(request));
assert.equal(corrected.status, 0);
assert.equal(JSON.parse(corrected.stdout).effects, detail.effects);
assert.equal(calls, 4);
