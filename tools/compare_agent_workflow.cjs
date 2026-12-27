'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const http = require('node:http');
const path = require('node:path');
const { once } = require('node:events');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { performance } = require('node:perf_hooks');
const execute = promisify(execFile);

// Compare the same synthetic task with direct SDK execution and guided preflight.
async function compare(consumer, dll, examples, parent) {
    if (!consumer || !dll || !examples || !parent) throw new Error('Missing test arguments');
    const directory = await fs.mkdtemp(path.join(parent, 'agent-workflow-'));
    let received = 0;
    const server = http.createServer((req, res) => {
        assert.equal(req.method, 'GET');
        assert.equal(req.url, '/api/tags');
        ++received;
        res.writeHead(received === 1 ? 503 : 200, { 'Content-Type': 'application/json' });
        res.end(JSON.stringify(received === 1 ? { error: 'unavailable' } : { models: [] }));
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    const port = String(server.address().port);
    const requestFile = path.join(directory, 'requests.jsonl');
    const rows = [];
    try {
        for (const method of ['sdk', 'guided_discovery', 'guided']) {
            received = 0;
            let calls = 0;
            const start = performance.now();
            async function invoke(program, args, input) {
                ++calls;
                const invocation = execute(program, args, { timeout: 10000, windowsHide: true });
                invocation.child.stdin.end(input);
                try {
                    const result = await invocation;
                    return { code: 0, ...result };
                } catch (error) {
                    if (typeof error.code !== 'number') throw error;
                    return { code: error.code, stdout: error.stdout, stderr: error.stderr };
                }
            }
            const invalid = { backend: 'ollama', operation: 'models', connect_timeout: 0 };
            const corrected = { backend: 'ollama', operation: 'models' };
            const runSdk = async request => {
                await fs.writeFile(requestFile, JSON.stringify(request) + '\n');
                return invoke(consumer, [dll, requestFile, '1', '--host', '127.0.0.1', '--port', port]);
            };
            let advice;
            if (method !== 'sdk') {
                if (method === 'guided_discovery') {
                    const discovery = await invoke(process.execPath,
                        [path.join(examples, 'discover_operations.cjs'), 'ollama', 'models']);
                    assert.equal(discovery.code, 0);
                    advice = JSON.parse(discovery.stdout);
                }
                const validate = request => invoke(process.execPath,
                    [path.join(examples, 'validate_request.cjs')], JSON.stringify(request));
                const rejected = await validate(invalid);
                assert.equal(rejected.code, 1);
                assert.equal(JSON.parse(rejected.stderr).hint, 'check_connect_timeout');
                const validation = await validate(corrected);
                assert.equal(validation.code, 0);
                // A known route needs no separate discovery call.
                advice = JSON.parse(validation.stdout);
            } else {
                const rejected = await runSdk(invalid);
                assert.equal(rejected.code, 1);
                assert.match(rejected.stderr, /Hermit status 1, HTTP 0/);
            }
            assert.equal(received, 0);
            const failure = await runSdk(corrected);
            assert.equal(failure.code, 1);
            assert.match(failure.stderr, /Hermit status 2, HTTP 503/);
            assert.equal(received, 1);
            // This fixture permits one explicit retry of a read-only operation.
            if (advice) {
                assert.equal(advice.effects, 'read_only');
                assert.equal(advice.retry_advice, 'retry_if_still_needed');
            }
            const success = await runSdk(corrected);
            assert.equal(success.code, 0);
            assert.deepEqual(JSON.parse(success.stdout).models, []);
            assert.equal(received, 2);
            rows.push({ method, tool_invocations: calls, http_calls: received, input_corrections: 1,
                retries: 1, success: true, elapsed_ms: Math.round((performance.now() - start) * 100) / 100 });
        }
        return rows;
    } finally {
        await new Promise(resolve => server.close(resolve));
        const resolvedParent = await fs.realpath(parent);
        const resolvedDirectory = await fs.realpath(directory);
        if (path.dirname(resolvedDirectory) !== resolvedParent || !path.basename(resolvedDirectory).startsWith('agent-workflow-'))
            throw new Error('Unexpected temporary directory');
        await fs.rm(resolvedDirectory, { recursive: true, force: true });
    }
}

if (require.main === module) compare(...process.argv.slice(2)).then(rows => {
    process.stdout.write(JSON.stringify(rows, null, 2) + '\n');
}).catch(() => { process.stderr.write('Agent workflow comparison failed.\n'); process.exitCode = 1; });

module.exports = { compare };
