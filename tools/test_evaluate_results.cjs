'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { evaluate } = require('./evaluate_results.cjs');

const suite = {
  variants: ['a', 'b'],
  cases: [
    { id: 'text', expect: { type: 'string', contains: 'hello' } },
    { id: 'json', expect: { type: 'object', required: ['answer'] } }
  ]
};

test('separates passes, mismatches, errors and missing results', () => {
  const result = evaluate(suite, [
    { case_id: 'text', variant: 'a', status: 'ok', output: 'hello', finish_reason: 'stop', metrics: { client_duration_ms: 20 } },
    { case_id: 'json', variant: 'a', status: 'ok', output: {} },
    { case_id: 'text', variant: 'b', status: 'error', metrics: { client_duration_ms: 0 } }
  ]);
  assert.deepEqual(result.counts, { pass: 1, mismatch: 1, error: 1, missing: 1 });
  assert.deepEqual(result.variants[0].metrics.client_duration_ms, { count: 1, mean: 20 });
  assert.deepEqual(result.variants[1].metrics.client_duration_ms, { count: 1, mean: 0 });
  assert.deepEqual(result.variants[0].metrics.server_input_tokens, { count: 0, mean: null });
  assert.equal(result.variants[0].finish_reasons.stop, 1);
  assert.equal(result.variants[0].finish_reasons.unknown, 1);
  assert.equal(JSON.stringify(result).includes('hello'), false);
});

test('rejects duplicate and unknown results and invalid metrics', () => {
  const record = { case_id: 'text', variant: 'a', status: 'ok', output: 'hello' };
  assert.throws(() => evaluate(suite, [record, record]));
  assert.throws(() => evaluate(suite, [{ ...record, variant: 'unknown' }]));
  assert.throws(() => evaluate(suite, [{ ...record, metrics: { server_input_tokens: -1 } }]));
  assert.throws(() => evaluate(suite, [{ ...record, metrics: { client_duration_ms: Infinity } }]));
  assert.throws(() => evaluate(suite, [{ ...record, finish_reason: 'arbitrary text' }]));
  assert.throws(() => evaluate({ ...suite, cases: [] }, []));
  assert.throws(() => evaluate({ ...suite, cases: [{ id: 'text', expect: { type: 'string', contain: 'hello' } }] }, []));
  assert.throws(() => evaluate({ ...suite, cases: Array(100001).fill(suite.cases[0]) }, []));
});

test('checks types before applying type-specific assertions', () => {
  const result = evaluate(suite, [
    { case_id: 'text', variant: 'a', status: 'ok', output: null },
    { case_id: 'json', variant: 'a', status: 'ok', output: [] }
  ]);
  assert.equal(result.counts.mismatch, 2);
});

test('combines expectations and rejects malformed or excessive groups', () => {
  const expect = { all: [{ type: 'string' }, { any: [{ contains: 'hello', type: 'string' },
    { contains: 'hi', type: 'string' }] }, { not: { type: 'string', contains: 'error' } }] };
  const grouped = { variants: ['a'], cases: [{ id: 'text', expect }] };
  const record = { case_id: 'text', variant: 'a', status: 'ok', output: 'hello' };
  assert.equal(evaluate(grouped, [record]).counts.pass, 1);
  assert.equal(evaluate(grouped, [{ ...record, output: 'hello error' }]).counts.mismatch, 1);
  for (const invalid of [{ all: [] }, { any: [null] }, { not: { type: 'string' }, type: 'string' },
    { all: Array(129).fill({ type: 'string' }) }]) {
    assert.throws(() => evaluate({ ...grouped, cases: [{ id: 'text', expect: invalid }] }, []));
  }
  let deep = { type: 'string' };
  for (let i = 0; i < 10; i++) deep = { not: deep };
  assert.throws(() => evaluate({ ...grouped, cases: [{ id: 'text', expect: deep }] }, []));
});

test('checks nested response content without confusing missing and null', () => {
  const expect = { at: '/choices/0/message/content', expect: { json: { all: [
    { type: 'object', required: ['answer'] }, { at: '/a~1b/~0key', expect: { type: 'null' } }
  ] } } };
  const grouped = { variants: ['a'], cases: [{ id: 'text', expect }] };
  const record = { case_id: 'text', variant: 'a', status: 'ok',
    output: { choices: [{ message: { content: '{"answer":42,"a/b":{"~key":null}}' } }] } };
  assert.equal(evaluate(grouped, [record]).counts.pass, 1);
  assert.equal(evaluate(grouped, [{ ...record, output: {} }]).counts.mismatch, 1);
  assert.equal(evaluate(grouped, [{ ...record, output: { choices: [{ message: { content: 'bad' } }] } }]).counts.mismatch, 1);
  for (const at of ['choices', '/bad~2']) {
    assert.throws(() => evaluate({ ...grouped, cases: [{ id: 'text', expect: { at, expect: { type: 'null' } } }] }, []));
  }
  const array = { variants: ['a'], cases: [{ id: 'text', expect: { at: '/00', expect: { type: 'number' } } }] };
  assert.equal(evaluate(array, [{ ...record, output: [1] }]).counts.mismatch, 1);
});

test('compares paired cases against a baseline without counting missing as regression', () => {
  const records = [
    { case_id: 'text', variant: 'a', status: 'ok', output: 'hello' },
    { case_id: 'text', variant: 'b', status: 'ok', output: 'bye' },
    { case_id: 'json', variant: 'a', status: 'ok', output: {} },
    { case_id: 'json', variant: 'b', status: 'ok', output: { answer: 1 } }
  ];
  const report = evaluate({ ...suite, baseline: 'a' }, records);
  assert.equal(report.comparisons[0].regressed, 1);
  assert.equal(report.comparisons[0].improved, 1);
  const incomplete = evaluate({ ...suite, baseline: 'a' }, records.slice(0, 3));
  assert.equal(incomplete.comparisons[0].inconclusive, 1);
  assert.throws(() => evaluate({ ...suite, baseline: 'unknown' }, []));
});

test('aggregates explicit review scores separately from deterministic checks', () => {
  const reviewed = { ...suite, baseline: 'a', review_scale: { min: 0, max: 5 } };
  const records = [
    { case_id: 'text', variant: 'a', status: 'ok', output: 'hello', review_score: 2 },
    { case_id: 'text', variant: 'b', status: 'ok', output: 'hello', review_score: 4 }
  ];
  const report = evaluate(reviewed, records);
  assert.deepEqual(report.variants[0].review, { count: 1, mean: 2 });
  assert.deepEqual(report.comparisons[0].review_delta, { count: 1, mean: 2 });
  assert.throws(() => evaluate(reviewed, [{ ...records[0], review_score: 6 }]));
  assert.throws(() => evaluate(suite, records));
});

test('reports CLI success, mismatch and invalid input with distinct exit codes', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hermit-eval-'));
  const suitePath = path.join(dir, 'suite.json');
  const resultsPath = path.join(dir, 'results.jsonl');
  const run = () => spawnSync(process.execPath, [path.join(__dirname, 'evaluate_results.cjs'), suitePath, resultsPath],
    { encoding: 'utf8' });
  try {
    fs.writeFileSync(suitePath, JSON.stringify({ variants: ['a'], cases: [suite.cases[0]] }));
    fs.writeFileSync(resultsPath, JSON.stringify({ case_id: 'text', variant: 'a', status: 'ok', output: 'hello' }));
    assert.equal(run().status, 0);
    fs.writeFileSync(resultsPath, '');
    assert.equal(run().status, 1);
    fs.writeFileSync(resultsPath, '{');
    const invalid = run();
    assert.equal(invalid.status, 2);
    assert.equal(invalid.stdout, '');
  } finally {
    for (const file of [suitePath, resultsPath]) if (fs.existsSync(file)) fs.unlinkSync(file);
    fs.rmdirSync(dir);
  }
});
