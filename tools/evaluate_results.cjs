'use strict';

const fs = require('node:fs');

const types = new Set(['null', 'boolean', 'number', 'string', 'array', 'object']);
const metricNames = ['client_duration_ms', 'client_first_output_ms', 'server_input_tokens', 'server_output_tokens',
  'server_total_tokens', 'server_cached_input_tokens', 'server_reasoning_tokens',
  'server_duration_ms', 'server_load_ms', 'server_output_ms'];
const finishReasons = ['stop', 'length', 'tool_calls', 'content_filter', 'cancelled', 'error', 'other'];
const failureKinds = ['launch', 'output_limit', 'invalid_output', 'terminated', 'usage', 'runtime', 'internal', 'exit'];
const validId = value => typeof value === 'string' && /^[a-zA-Z0-9_.-]{1,80}$/.test(value);
const valueType = value => value === null ? 'null' : Array.isArray(value) ? 'array' : typeof value;
const object = value => value !== null && typeof value === 'object' && !Array.isArray(value);
const pointer = value => typeof value === 'string' && (value === '' || value.startsWith('/'))
  && !/~(?![01])/u.test(value);
const missing = Symbol('missing');

function select(value, path) {
  if (path === '') return value;
  for (const part of path.slice(1).split('/')) {
    const key = part.replace(/~1/g, '/').replace(/~0/g, '~');
    if (value === null || typeof value !== 'object'
        || (Array.isArray(value) && !/^(0|[1-9]\d*)$/.test(key))
        || !Object.hasOwn(value, key)) return missing;
    value = value[key];
  }
  return value;
}

function validateExpectation(expect, depth = 0, budget = { nodes: 0 }) {
  if (!object(expect) || depth > 8 || ++budget.nodes > 128) throw new Error('Invalid expectation');
  if (Object.hasOwn(expect, 'at')) {
    if (Object.keys(expect).length !== 2 || !pointer(expect.at) || !Object.hasOwn(expect, 'expect')) throw new Error('Invalid pointer');
    validateExpectation(expect.expect, depth + 1, budget);
    return;
  }
  if (Object.hasOwn(expect, 'json')) {
    if (Object.keys(expect).length !== 1) throw new Error('Invalid JSON condition');
    validateExpectation(expect.json, depth + 1, budget);
    return;
  }
  const groups = ['all', 'any', 'not'].filter(key => Object.hasOwn(expect, key));
  if (groups.length) {
    if (groups.length !== 1 || Object.keys(expect).length !== 1) throw new Error('Invalid group');
    const children = groups[0] === 'not' ? [expect.not] : expect[groups[0]];
    if (!Array.isArray(children) || !children.length) throw new Error('Invalid group');
    for (const child of children) validateExpectation(child, depth + 1, budget);
    return;
  }
  if (!types.has(expect.type) || !Object.keys(expect).every(key => ['type', 'required', 'contains'].includes(key))
      || (expect.required !== undefined && (!Array.isArray(expect.required)
        || !expect.required.every(key => typeof key === 'string') || expect.type !== 'object'))
      || (expect.contains !== undefined && (typeof expect.contains !== 'string' || expect.type !== 'string'))) {
    throw new Error('Invalid expectation');
  }
}

function matches(value, expect) {
  if (Object.hasOwn(expect, 'at')) {
    const selected = select(value, expect.at);
    return selected !== missing && matches(selected, expect.expect);
  }
  if (Object.hasOwn(expect, 'json')) {
    if (typeof value !== 'string') return false;
    let parsed;
    try { parsed = JSON.parse(value); } catch { return false; }
    return matches(parsed, expect.json);
  }
  if (expect.all) return expect.all.every(child => matches(value, child));
  if (expect.any) return expect.any.some(child => matches(value, child));
  if (expect.not) return !matches(value, expect.not);
  return valueType(value) === expect.type
    && (!expect.required || expect.required.every(key => Object.hasOwn(value, key)))
    && (expect.contains === undefined || value.includes(expect.contains));
}

function evaluate(suite, records) {
  if (!object(suite) || !Array.isArray(suite.cases) || !suite.cases.length
      || !Array.isArray(suite.variants) || !suite.variants.length) throw new Error('Invalid suite');
  const variants = new Set(suite.variants);
  if (variants.size !== suite.variants.length || !suite.variants.every(validId)) throw new Error('Invalid variants');
  if (suite.baseline !== undefined && !variants.has(suite.baseline)) throw new Error('Invalid baseline');
  if (suite.review_scale !== undefined && (!object(suite.review_scale)
      || !Number.isFinite(suite.review_scale.min) || !Number.isFinite(suite.review_scale.max)
      || !Number.isFinite(suite.review_scale.max - suite.review_scale.min)
      || suite.review_scale.min >= suite.review_scale.max)) throw new Error('Invalid review scale');
  if (suite.cases.length * suite.variants.length > 100000) throw new Error('Suite too large');
  const cases = new Map();
  for (const item of suite.cases) {
    if (!object(item) || !validId(item.id) || cases.has(item.id)) throw new Error('Invalid case');
    validateExpectation(item.expect);
    cases.set(item.id, item.expect);
  }
  const results = new Map();
  for (const record of records) {
    if (!object(record) || !cases.has(record.case_id) || !variants.has(record.variant)
        || !['ok', 'error'].includes(record.status)
        || (record.status === 'ok' && !Object.hasOwn(record, 'output'))) throw new Error('Invalid result');
    if (record.metrics !== undefined && (!object(record.metrics) || Object.entries(record.metrics).some(([name, value]) =>
      !metricNames.includes(name) || !Number.isFinite(value) || value < 0
      || (name.endsWith('_tokens') && !Number.isSafeInteger(value))))) throw new Error('Invalid metrics');
    if (record.finish_reason !== undefined && !finishReasons.includes(record.finish_reason)) throw new Error('Invalid reason');
    if (record.failure_kind !== undefined && (record.status !== 'error' || !failureKinds.includes(record.failure_kind))) {
      throw new Error('Invalid failure kind');
    }
    if (record.review_score !== undefined && (record.status !== 'ok' || !suite.review_scale
        || !Number.isFinite(record.review_score) || record.review_score < suite.review_scale.min
        || record.review_score > suite.review_scale.max)) throw new Error('Invalid review score');
    const key = JSON.stringify([record.case_id, record.variant]);
    if (results.has(key)) throw new Error('Duplicate result');
    results.set(key, record);
  }
  const counts = { pass: 0, mismatch: 0, error: 0, missing: 0 };
  const variantsSummary = [];
  for (const variant of suite.variants) {
    const summary = { variant, pass: 0, mismatch: 0, error: 0, missing: 0 };
    const metrics = Object.fromEntries(metricNames.map(name => [name, { count: 0, mean: null }]));
    const reasons = Object.fromEntries([...finishReasons, 'unknown'].map(reason => [reason, 0]));
    const failures = Object.fromEntries([...failureKinds, 'unknown'].map(kind => [kind, 0]));
    const review = { count: 0, mean: null };
    const casesSummary = [];
    for (const [id, expect] of cases) {
      const record = results.get(JSON.stringify([id, variant]));
      let status = !record ? 'missing' : record.status === 'error' ? 'error' : 'pass';
      if (status === 'pass') {
        const value = record.output;
        if (!matches(value, expect)) status = 'mismatch';
      }
      counts[status]++;
      summary[status]++;
      if (record) reasons[record.finish_reason ?? 'unknown']++;
      if (status === 'error') failures[record.failure_kind ?? 'unknown']++;
      if (record?.review_score !== undefined) {
        review.count++;
        review.mean = review.count === 1 ? record.review_score
          : review.mean * (1 - 1 / review.count) + record.review_score / review.count;
      }
      if (record?.metrics) {
        for (const name of metricNames) {
          const value = record.metrics[name];
          if (value === undefined) continue;
          const metric = metrics[name];
          metric.count++;
          metric.mean = metric.count === 1 ? value : metric.mean + (value - metric.mean) / metric.count;
        }
      }
      casesSummary.push({ case_id: id, status, ...(record?.failure_kind ? { failure_kind: record.failure_kind } : {}) });
    }
    variantsSummary.push({ ...summary, metrics, finish_reasons: reasons, failure_kinds: failures,
      ...(suite.review_scale ? { review } : {}), cases: casesSummary });
  }
  const report = { counts, variants: variantsSummary };
  if (suite.baseline !== undefined) {
    const baseline = variantsSummary.find(item => item.variant === suite.baseline);
    report.comparisons = variantsSummary.filter(item => item !== baseline).map(item => {
      const changes = { improved: 0, regressed: 0, unchanged: 0, inconclusive: 0 };
      const cases = item.cases.map((entry, index) => {
        const before = baseline.cases[index].status;
        const after = entry.status;
        const change = !['pass', 'mismatch'].includes(before) || !['pass', 'mismatch'].includes(after)
          ? 'inconclusive' : before === after ? 'unchanged' : after === 'pass' ? 'improved' : 'regressed';
        changes[change]++;
        return { case_id: entry.case_id, baseline_status: before, status: after, change };
      });
      const comparison = { baseline: suite.baseline, variant: item.variant, ...changes, cases };
      if (suite.review_scale) {
        let count = 0;
        let mean = null;
        for (const entry of item.cases) {
          const before = results.get(JSON.stringify([entry.case_id, suite.baseline]))?.review_score;
          const after = results.get(JSON.stringify([entry.case_id, item.variant]))?.review_score;
          if (before === undefined || after === undefined) continue;
          const delta = after - before;
          count++;
          mean = count === 1 ? delta : mean * (1 - 1 / count) + delta / count;
        }
        comparison.review_delta = { count, mean };
      }
      return comparison;
    });
  }
  return report;
}

function readInput(path) {
  if (fs.statSync(path).size > 16 * 1024 * 1024) throw new Error('Input too large');
  return fs.readFileSync(path, 'utf8');
}

if (require.main === module) {
  try {
    if (process.argv.length !== 4) throw new Error('Usage');
    const suite = JSON.parse(readInput(process.argv[2]));
    const lines = readInput(process.argv[3]).split(/\r?\n/).filter(line => line.trim());
    const report = evaluate(suite, lines.map(line => JSON.parse(line)));
    process.stdout.write(JSON.stringify(report, null, 2) + '\n');
    process.exitCode = report.counts.pass === Object.values(report.counts).reduce((a, b) => a + b, 0) ? 0 : 1;
  } catch {
    process.stderr.write('Invalid evaluation input or usage.\n');
    process.exitCode = 2;
  }
}

module.exports = { evaluate, select, pointer, missing };
