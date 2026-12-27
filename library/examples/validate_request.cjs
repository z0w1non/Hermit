'use strict';

// Validate a request before passing it to the SDK consumer.
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const root = path.resolve(__dirname, '..');

// Return fixed guidance only. Never include request values or unknown field names.
function rejectionHint(request) {
    if (!request || typeof request !== 'object' || Array.isArray(request)) return 'expected_object';
    for (const field of ['connect_timeout', 'request_timeout']) {
        const value = request[field];
        if (value !== undefined && (!Number.isInteger(value) || value < 1 || value > 2147483))
            return field === 'connect_timeout' ? 'check_connect_timeout' : 'check_request_timeout';
    }
    for (const [a, b] of [['body', 'body_json'], ['headers', 'headers_json'],
        ['inputs', 'inputs_json'], ['tokens', 'tokens_json']]) {
        if (Object.hasOwn(request, a) && Object.hasOwn(request, b)) return 'remove_conflicting_fields';
    }
    const index = JSON.parse(fs.readFileSync(path.join(root, 'contracts', 'index.json'), 'utf8'));
    const route = index.routes.find(item => item.backend === request.backend && item.operation === request.operation);
    if (!route) return 'check_backend_and_operation';
    if (request.action !== undefined && !route.actions.includes(request.action)) return 'check_action';
    return 'check_request_schema';
}

try {
    const input = fs.readFileSync(0);
    const validation = spawnSync(process.execPath, [path.join(root, 'validate.cjs')], {
        input, stdio: ['pipe', 'ignore', 'ignore'], windowsHide: true
    });
    if (validation.error || validation.status === null || validation.status === 2) {
        process.exitCode = 2;
    } else if (validation.status !== 0) {
        const hint = rejectionHint(JSON.parse(input.toString('utf8')));
        process.stderr.write(JSON.stringify({ error: 'invalid_request', hint }) + '\n');
        process.exitCode = 1;
    } else {
        const request = JSON.parse(input.toString('utf8'));
        const index = JSON.parse(fs.readFileSync(path.join(root, 'contracts', 'index.json'), 'utf8'));
        const route = index.routes.find(item => item.backend === request.backend && item.operation === request.operation);
        if (!route) throw new Error('Route unavailable');
        process.stdout.write(JSON.stringify({
            backend: route.backend, operation: route.operation, action: request.action,
            effects: route.action_effects?.[request.action] ?? route.effects,
            retry_advice: route.action_retry_advice?.[request.action] ?? route.retry_advice,
            callback: route.callback
        }) + '\n');
    }
} catch {
    process.exitCode = 2;
}
