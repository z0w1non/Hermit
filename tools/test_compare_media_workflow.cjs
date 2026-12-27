'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const { compare } = require('./compare_media_workflow.cjs');

test('recovers media workflow without repeating successful steps', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE || !process.env.HERMIT_TEST_TEMP_DIRECTORY
}, async () => {
  const rows = await compare(process.env.HERMIT_TEST_EXECUTABLE, process.env.HERMIT_TEST_TEMP_DIRECTORY);
  assert.deepEqual(rows.map(row => row.method), process.platform === 'win32'
    ? ['hermit', 'direct', 'hermit-powershell'] : ['hermit', 'direct']);
  assert.ok(rows.every(row => row.text_calls === 1 && row.image_calls === 1
    && row.audio_calls === 2 && row.recovered_without_image_retry
    && Number.isFinite(row.recovery_ms) && row.recovery_ms >= 0));
});
