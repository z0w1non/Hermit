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
    const detailed = discover(route.backend, route.operation, undefined, true);
    assert.deepEqual(detailed.path_request_schemas, route.path_request_schemas);
    assert.deepEqual(detailed.path_response_schemas, route.path_response_schemas);
    for (const line of result.example_lines) {
        const request = JSON.parse(lines[line - 1]);
        assert.equal(request.backend, route.backend);
        assert.equal(request.operation, route.operation);
    }
}
function run(...args) {
    return spawnSync(process.execPath, [example, ...args], { encoding: 'utf8' });
}
for (const [backend, operation] of [['ollama', 'speech'], ['llama-cpp', 'speech'],
    ['vllm', 'speech'], ['llama-cpp', 'tts']]) {
    assert.equal(discover(backend, operation).callback, 'operation_dependent');
}
const selected = run('ollama', 'models');
assert.equal(selected.status, 0);
assert.match(selected.stdout, /^[\x00-\x7f]*$/);
assert.equal(JSON.parse(selected.stdout).description, discover('ollama', 'models').description);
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
        assert.deepEqual(discover(route.backend, route.operation, name, true).selected_action.response_schema,
            route.action_response_schemas?.[name] ?? route.response_schema);
    }
}
const editor = JSON.parse(run('style-bert-vits2', 'request', '--schemas').stdout);
assert.deepEqual(editor.path_request_schemas['/api/synthesis'].required,
    ['model', 'modelFile', 'text', 'moraToneList']);
assert.equal(editor.path_response_schemas['/api/normalize'].type, 'string');
assert.equal(editor.path_method_effects['/api/user_dict_word/{uuid}'].PUT, 'may_change_server_state');
assert.ok(!Object.hasOwn(JSON.parse(run('style-bert-vits2', 'request').stdout), 'path_request_schemas'));
assert.equal(run('ollama', 'models', '--schemas', 'extra').status, 2);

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

for (const [method, pathName, body, effect, advice] of [
    ['GET', '/api/models_info', undefined, 'read_only', 'retry_if_still_needed'],
    ['POST', '/api/g2p', { text: 'hello' }, 'read_only', 'retry_if_still_needed'],
    ['POST', '/api/user_dict_word', { surface: 'word', pronunciation: 'ワード', accent_type: 0 },
        'may_change_server_state', 'inspect_state_before_retry'],
    ['DELETE', '/api/user_dict_word/550e8400-e29b-41d4-a716-446655440000', undefined,
        'may_change_server_state', 'inspect_state_before_retry'],
    ['GET', '/extension/custom', undefined, 'operation_dependent', 'inspect_state_before_retry']
]) {
    const request = { backend: 'style-bert-vits2', operation: 'request', method, path: pathName, body };
    const result = invoke([validate], JSON.stringify(request));
    assert.equal(result.status, 0);
    assert.equal(JSON.parse(result.stdout).effects, effect);
    assert.equal(JSON.parse(result.stdout).retry_advice, advice);
}

for (const [method, pathName, effect] of [
    ['GET', '/api/tags', 'read_only'], ['HEAD', '/api/version', 'read_only'],
    ['POST', '/api/tags', 'operation_dependent'], ['POST', '/api/create', 'operation_dependent'],
    ['GET', '/api/unknown', 'operation_dependent']
]) {
    const request = { backend: 'ollama', operation: 'request', method, path: pathName };
    const result = invoke([validate], JSON.stringify(request));
    assert.equal(result.status, 0);
    assert.equal(JSON.parse(result.stdout).effects, effect);
    assert.equal(JSON.parse(result.stdout).retry_advice,
        effect === 'read_only' ? 'retry_if_still_needed' : 'inspect_state_before_retry');
}

const { requestGuidance } = require(path.join(root, 'validate.cjs'));
for (const route of index.routes.filter(route => route.operation === 'request' && route.path_method_effects)) {
    for (const [endpoint, methods] of Object.entries(route.path_method_effects)) {
        if (endpoint.includes('{')) continue;
        for (const [method, effect] of Object.entries(methods)) {
            if (effect !== 'read_only' || !['GET', 'HEAD'].includes(method)) continue;
            const request = { backend: route.backend, operation: 'request', path: endpoint, method };
            assert.equal(requestGuidance(route, request).effects, 'read_only');
            assert.equal(requestGuidance(route, { ...request, path: endpoint + '?reload=1' }).effects,
                route.effects, 'Unreviewed query must retain the conservative guidance');
            assert.equal(requestGuidance(route, { ...request, body: {} }).effects,
                route.effects, 'Unexpected body must retain the conservative guidance');
        }
    }
}
