'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { compare } = require('./compare_repeated_sdk.cjs');

test('compares repeated SDK, CLI and HTTP model discovery', {
  skip: !process.env.HERMIT_TEST_REPEATED_SDK || !process.env.HERMIT_TEST_DLL || !process.env.HERMIT_TEST_EXECUTABLE
}, async () => {
  const rows = await compare(process.env.HERMIT_TEST_REPEATED_SDK, process.env.HERMIT_TEST_DLL,
    process.env.HERMIT_TEST_EXECUTABLE);
  assert.deepEqual(rows.map(row => row.method), ['sdk', 'cli', 'direct']);
  assert.ok(rows.every(row => row.call_ms.length === 4));
});
