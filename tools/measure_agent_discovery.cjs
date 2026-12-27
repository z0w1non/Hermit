'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { performance } = require('node:perf_hooks');
const root = path.resolve(__dirname, '..', 'library');
const contracts = path.join(root, 'contracts');
const example = path.join(root, 'examples', 'discover_operations.cjs');

function measure() {
    const files = ['index.json', 'ollama.json', 'common.json'];
    const start = performance.now();
    const documents = files.map(file => fs.readFileSync(path.join(contracts, file)));
    const [index, backend, common] = documents.map(bytes => JSON.parse(bytes));
    const route = index.routes.find(item => item.backend === 'ollama' && item.operation === 'models');
    const schema = backend.oneOf.find(item => item.properties?.operation?.const === 'models');
    const manual = { actions: route.actions, response: route.response, effects: route.effects,
        retry_advice: route.retry_advice, request_schema: schema, common_required: common.$defs.request.required };
    const manualMs = performance.now() - start;
    const guidedStart = performance.now();
    const result = spawnSync(process.execPath, [example, 'ollama', 'models']);
    assert.equal(result.status, 0);
    const guided = JSON.parse(result.stdout);
    for (const key of Object.keys(manual)) assert.deepEqual(guided[key], manual[key]);
    return {
        manual: { document_reads: files.length, caller_bytes: documents.reduce((n, bytes) => n + bytes.length, 0),
            elapsed_ms: Math.round(manualMs * 100) / 100 },
        guided: { tool_invocations: 1, caller_bytes: result.stdout.length,
            elapsed_ms: Math.round((performance.now() - guidedStart) * 100) / 100 }
    };
}

if (require.main === module) {
    process.stdout.write(JSON.stringify([measure(), measure(), measure()], null, 2) + '\n');
}

module.exports = { measure };
