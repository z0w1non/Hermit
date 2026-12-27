'use strict';

// Validate a request before passing it to the SDK consumer.
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const root = path.resolve(__dirname, '..');

try {
    const input = fs.readFileSync(0);
    const validation = spawnSync(process.execPath, [path.join(root, 'validate.cjs')], {
        input, stdio: ['pipe', 'ignore', 'ignore'], windowsHide: true
    });
    if (validation.error || validation.status === null || validation.status === 2) {
        process.exitCode = 2;
    } else if (validation.status !== 0) {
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
