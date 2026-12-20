'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const run = (args, input) => spawnSync(process.execPath, [path.join(__dirname, 'select_json.cjs'), ...args],
  { input, encoding: 'utf8' });

test('selects JSON and JSONL values including null and escaped keys', () => {
  const single = run(['/a~1b/~0key'], '{"a/b":{"~key":null}}');
  assert.equal(single.status, 0);
  assert.equal(single.stdout, 'null\n');
  const lines = run(['/value', 'jsonl'], '{"value":1}\n{"value":2}\n');
  assert.equal(lines.status, 0);
  assert.equal(lines.stdout, '1\n2\n');
});

test('rejects missing paths and malformed documents without partial output', () => {
  for (const result of [run(['/x', 'jsonl'], '{"x":1}\n{}'), run(['/x'], '{'), run(['/bad~2'], '{}')]) {
    assert.equal(result.status, 2);
    assert.equal(result.stdout, '');
  }
});
