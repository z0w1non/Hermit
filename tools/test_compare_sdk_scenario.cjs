'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { compare } = require('./compare_sdk_scenario.cjs');

test('compares SDK model discovery with direct HTTP', {
  skip: !process.env.HERMIT_TEST_SDK_EXAMPLE || !process.env.HERMIT_TEST_DLL || !process.env.HERMIT_TEST_TEMP_DIRECTORY
}, async () => {
  const rows = await compare(process.env.HERMIT_TEST_SDK_EXAMPLE, process.env.HERMIT_TEST_DLL,
    process.env.HERMIT_TEST_TEMP_DIRECTORY);
  assert.equal(rows.length, 4);
  assert.ok(rows.every(row => row.calls === 1 && Number.isFinite(row.elapsed_ms)));
});
