'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const http = require('node:http');
const { validate, collect, extractMetrics, extractStreamMetrics, extractNdjsonMetrics, expandManifest } = require('./collect_evaluation.cjs');
const { evaluate } = require('./evaluate_results.cjs');

const run = { case_id: 'a', variant: 'v', format: 'json', args: ['-e', 'process.stdout.write(\'{"answer":42}\')'] };

test('validates all runs before execution', () => {
  assert.doesNotThrow(() => validate({ executable: process.execPath, runs: [run] }));
  assert.throws(() => validate({ executable: process.execPath, runs: [run, run] }));
  assert.throws(() => validate({ executable: process.execPath, runs: [{ ...run, metrics: 'unknown' }] }));
  for (const timeout_ms of [0, -1, 1.5, 2147483648])
    assert.throws(() => validate({ executable: process.execPath, runs: [{ ...run, timeout_ms }] }));
  assert.doesNotThrow(() => validate({ executable: process.execPath, runs: [{ ...run, timeout_ms: 1 }] }));
});

test('classifies an expired run without saving partial output', async () => {
  const result = await collect(process.execPath, { ...run, timeout_ms: 100,
    args: ['-e', 'process.stdout.write("partial"); setInterval(() => {}, 1000)'] });
  assert.equal(result.status, 'error');
  assert.equal(result.failure_kind, 'timeout');
  assert.equal(Object.hasOwn(result, 'output'), false);
});

test('validates each NDJSON record before recording success', async () => {
  const invoke = text => collect(process.execPath, { ...run, format: 'ndjson',
    args: ['-e', 'process.stdout.write(process.argv[1])', text] });
  const valid = await invoke('{"done":false}\n{"done":true}\n');
  assert.equal(valid.status, 'ok');
  assert.equal(valid.output, '{"done":false}\n{"done":true}\n');
  for (const text of ['', '{"done":true}\ninvalid\n']) {
    const result = await invoke(text);
    assert.equal(result.failure_kind, 'invalid_output');
    assert.equal(Object.hasOwn(result, 'output'), false);
  }
});

test('rejects malformed UTF-8 in structured output', async () => {
  for (const format of ['json', 'ndjson', 'sse']) {
    const result = await collect(process.execPath, { ...run, format,
      args: ['-e', 'process.stdout.write(Buffer.from([123,34,120,34,58,34,255,34,125]))'] });
    assert.equal(result.failure_kind, 'invalid_output');
    assert.equal(Object.hasOwn(result, 'output'), false);
  }
  const valid = await collect(process.execPath, { ...run,
    args: ['-e', 'process.stdout.write(JSON.stringify({text:"日本語😀"}))'] });
  assert.equal(valid.output.text, '日本語😀');
});

test('timeout closes stdout inherited by a short-lived descendant', async () => {
  const start = performance.now();
  const result = await collect(process.execPath, { ...run, timeout_ms: 500, args: ['-e',
    'require("node:child_process").spawn(process.execPath,["-e","setTimeout(()=>{},3000)"],{stdio:["ignore",1,"ignore"]}); setInterval(()=>{},1000)'] });
  assert.equal(result.failure_kind, 'timeout');
  assert.ok(performance.now() - start < 2800);
});

test('output limit closes inherited stdout and preserves the first failure', async () => {
  const start = performance.now();
  const result = await collect(process.execPath, { ...run, timeout_ms: 5000, args: ['-e',
    'require("node:child_process").spawn(process.execPath,["-e","setTimeout(()=>{},3000)"],{stdio:["ignore",1,"ignore"]}); process.stdout.write(Buffer.alloc(17*1024*1024)); setInterval(()=>{},1000)'] });
  assert.equal(result.failure_kind, 'output_limit');
  assert.equal(Object.hasOwn(result, 'output'), false);
  assert.ok(performance.now() - start < 2800);
});

test('expands reusable cases and variants in stable order', () => {
  const matrix = { executable: process.execPath,
    cases: [{ id: 'a', args: ['hello'] }, { id: 'b', args: ['world'] }],
    variants: [{ id: 'v', args: ['-e', 'script'], format: 'text' },
      { id: 'w', args: ['-e', 'other'], format: 'json' }] };
  const expanded = expandManifest(matrix);
  validate(expanded);
  assert.deepEqual(expanded.runs.map(run => [run.case_id, run.variant, run.args]), [
    ['a', 'v', ['-e', 'script', 'hello']], ['b', 'v', ['-e', 'script', 'world']],
    ['a', 'w', ['-e', 'other', 'hello']], ['b', 'w', ['-e', 'other', 'world']]
  ]);
  assert.throws(() => expandManifest({ ...matrix, runs: [] }));
  assert.throws(() => expandManifest({ ...matrix, cases: [matrix.cases[0], matrix.cases[0]] }));
  assert.throws(() => expandManifest({ ...matrix, variants: [] }));
  assert.throws(() => validate(expandManifest({ ...matrix, variants: [{ id: 'v', args: [], format: 'bad' }] })));
  const timed = expandManifest({ ...matrix, variants: [{ id: 'v', args: [], format: 'text', timeout_ms: 50 }] });
  validate(timed);
  assert.ok(timed.runs.every(run => run.timeout_ms === 50));
});

test('collects output and client timing without recording arguments', async () => {
  const result = await collect(process.execPath, run);
  assert.equal(result.status, 'ok');
  assert.deepEqual(result.output, { answer: 42 });
  assert.ok(result.metrics.client_duration_ms >= result.metrics.client_first_output_ms);
  assert.equal(JSON.stringify(result).includes('process.stdout'), false);
  assert.equal(evaluate({ variants: ['v'], cases: [{ id: 'a', expect: { type: 'object', required: ['answer'] } }] }, [result]).counts.pass, 1);
});

test('distinguishes invalid JSON, nonzero exit and launch failure', async () => {
  for (const args of [['-e', 'process.stdout.write("bad")'], ['-e', 'process.exit(3)']]) {
    assert.equal((await collect(process.execPath, { ...run, args })).status, 'error');
  }
  assert.equal((await collect(path.join(os.tmpdir(), 'nonexistent-hermit-test-executable'), run)).status, 'error');
  assert.equal((await collect(process.execPath, { ...run, args: ['-e', 'process.exit(130)'] })).status, 'error');
  assert.equal((await collect(process.execPath, { ...run, args: ['-e', 'process.kill(process.pid)'] })).status, 'error');
  const usage = await collect(process.execPath, { ...run, args: ['-e', 'process.exit(2)'] });
  assert.equal(usage.failure_kind, 'usage');
  assert.equal((await collect(process.execPath, { ...run, args: ['-e', 'process.stdout.write("bad")'] })).failure_kind, 'invalid_output');
  assert.equal((await collect(path.join(os.tmpdir(), 'nonexistent-hermit-test-executable'), run)).failure_kind, 'launch');
  const report = evaluate({ variants: ['v'], cases: [{ id: 'a', expect: { type: 'object' } }] }, [usage]);
  assert.equal(report.variants[0].failure_kinds.usage, 1);
  assert.equal(report.variants[0].cases[0].failure_kind, 'usage');
  const limited = await collect(process.execPath, { ...run, args: ['-e', 'process.stdout.write(Buffer.alloc(17 * 1024 * 1024))'] });
  assert.equal(limited.failure_kind, 'output_limit');
});

test('extracts only recognized server metrics', () => {
  assert.deepEqual(extractMetrics({ usage: { prompt_tokens: 0, completion_tokens: 4 }, choices: [{ finish_reason: 'stop' }] }, 'openai-chat'),
    { metrics: { server_input_tokens: 0, server_output_tokens: 4 }, finish_reason: 'stop' });
  assert.deepEqual(extractMetrics({ usage: { input_tokens: -1, output_tokens: 3 } }, 'openai-responses'),
    { metrics: { server_output_tokens: 3 } });
  assert.deepEqual(extractMetrics({ usage: { total_tokens: 9, input_tokens_details: { cached_tokens: 2 },
    output_tokens_details: { reasoning_tokens: 3 } } }, 'openai-responses'),
  { metrics: { server_total_tokens: 9, server_cached_input_tokens: 2, server_reasoning_tokens: 3 } });
});

test('extracts final stream usage without treating missing chunks as zero', () => {
  const stream = 'data: {"choices":[{"finish_reason":null}]}\n\n'
    + 'data: {"choices":[{"finish_reason":"length"}],"usage":{"prompt_tokens":2,"completion_tokens":4}}\n\n'
    + 'data: [DONE]\n\n';
  assert.deepEqual(extractStreamMetrics(stream, 'openai-chat'),
    { metrics: { server_input_tokens: 2, server_output_tokens: 4 }, finish_reason: 'length' });
  assert.deepEqual(extractStreamMetrics('data: null\n\n', 'openai-responses'), { metrics: {} });
  assert.deepEqual(extractStreamMetrics('data: {"response":{"usage":{"input_tokens":7}}}\n\n', 'openai-responses'),
    { metrics: { server_input_tokens: 7 } });
});

test('reads native generation counts only from completed Ollama responses', () => {
  const final = { done: true, done_reason: 'stop', prompt_eval_count: 3, eval_count: 0 };
  const expected = { metrics: { server_input_tokens: 3, server_output_tokens: 0 }, finish_reason: 'stop' };
  assert.deepEqual(extractMetrics(final, 'ollama'), expected);
  assert.deepEqual(extractNdjsonMetrics('{"done":false}\n' + JSON.stringify(final)), expected);
  assert.deepEqual(extractNdjsonMetrics('bad\n' + JSON.stringify(final)), { metrics: {} });
  assert.deepEqual(extractMetrics({ done: false, eval_count: 5 }, 'ollama'), { metrics: {} });
  assert.deepEqual(extractMetrics({ done: true, total_duration: 2000000, load_duration: 1000000,
    eval_duration: 500000, prompt_eval_cached_count: 2 }, 'ollama'),
  { metrics: { server_cached_input_tokens: 2, server_duration_ms: 2, server_load_ms: 1, server_output_ms: 0.5 } });
});

test('never overwrites an existing result file', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hermit-eval-'));
  try {
    const manifest = path.join(dir, 'manifest.json');
    const output = path.join(dir, 'results.jsonl');
    fs.writeFileSync(manifest, JSON.stringify({ executable: process.execPath, runs: [run] }));
    fs.writeFileSync(output, 'existing');
    const result = spawnSync(process.execPath, [path.join(__dirname, 'collect_evaluation.cjs'), manifest, output]);
    assert.equal(result.status, 2);
    assert.equal(fs.readFileSync(output, 'utf8'), 'existing');
    const invalidOutput = spawnSync(process.execPath, [path.join(__dirname, 'collect_evaluation.cjs'), manifest, dir]);
    assert.equal(invalidOutput.status, 2);
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('collection JSONL is consumed by the evaluation CLI', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hermit-pipeline-'));
  try {
    const manifest = path.join(dir, 'manifest.json');
    const results = path.join(dir, 'results.jsonl');
    const suiteFile = path.join(dir, 'suite.json');
    fs.writeFileSync(manifest, JSON.stringify({ executable: process.execPath, runs: [run] }));
    fs.writeFileSync(suiteFile, JSON.stringify({
      variants: ['v'], cases: [{ id: 'a', expect: { type: 'object', required: ['answer'] } }]
    }));
    const collected = spawnSync(process.execPath, [path.join(__dirname, 'collect_evaluation.cjs'), manifest, results]);
    assert.equal(collected.status, 0);
    const evaluated = spawnSync(process.execPath, [path.join(__dirname, 'evaluate_results.cjs'), suiteFile, results], { encoding: 'utf8' });
    assert.equal(evaluated.status, 0);
    assert.equal(JSON.parse(evaluated.stdout).counts.pass, 1);
  } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});

test('collects native CLI responses and usage from loopback', { skip: !process.env.HERMIT_TEST_EXECUTABLE }, async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hermit-collect-'));
  const requests = [];
  const server = http.createServer((req, res) => {
    let body = '';
    req.on('data', chunk => { body += chunk; });
    req.on('end', () => {
      requests.push([req.method, req.url, JSON.parse(body).prompt]);
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({ response: 'hello', done: true, done_reason: 'stop', prompt_eval_count: 2, eval_count: 1 }));
    });
  });
  const execute = promisify(execFile);
  try {
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    const manifest = path.join(dir, 'manifest.json');
    const results = path.join(dir, 'results.jsonl');
    const suiteFile = path.join(dir, 'suite.json');
    fs.writeFileSync(manifest, JSON.stringify({
      executable: process.env.HERMIT_TEST_EXECUTABLE,
      variants: [{ id: 'native', format: 'json', metrics: 'ollama', args: [
        'backend-api', 'request', '--config', '', '--backend', 'ollama', '--backend-host', '127.0.0.1',
        '--backend-port', String(server.address().port), '--http-path', '/api/generate', '--http-method', 'POST'
      ] }],
      cases: [{ id: 'a', args: ['--request-json', '{"prompt":"hello","stream":false}'] },
        { id: 'b', args: ['--request-json', '{"prompt":"world","stream":false}'] }]
    }));
    fs.writeFileSync(suiteFile, JSON.stringify({ variants: ['native'],
      cases: ['a', 'b'].map(id => ({ id, expect: { at: '/response', expect: { type: 'string', contains: 'hello' } } })) }));
    await execute(process.execPath, [path.join(__dirname, 'collect_evaluation.cjs'), manifest, results], { timeout: 15000 });
    const { stdout } = await execute(process.execPath, [path.join(__dirname, 'evaluate_results.cjs'), suiteFile, results]);
    const report = JSON.parse(stdout);
    assert.equal(report.counts.pass, 2);
    assert.deepEqual(report.variants[0].metrics.server_output_tokens, { count: 2, mean: 1 });
    assert.deepEqual(requests, [['POST', '/api/generate', 'hello'], ['POST', '/api/generate', 'world']]);
  } finally {
    await new Promise(resolve => server.close(resolve));
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
