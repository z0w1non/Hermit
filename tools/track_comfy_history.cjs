'use strict';

const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { performance } = require('node:perf_hooks');
const execute = promisify(execFile);
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
const safeId = id => typeof id === 'string' && /^[a-zA-Z0-9_-]{1,128}$/.test(id);

function state(history, id) {
  if (!history || typeof history !== 'object' || Array.isArray(history)) return 'unknown';
  if (!Object.hasOwn(history, id)) return 'pending';
  const status = history[id]?.status;
  if (!status || typeof status !== 'object') return 'unknown';
  if (status.status_str === 'error') return 'failed';
  if (status.status_str === 'success' && status.completed === true) return 'completed';
  if (status.completed === false) return 'pending';
  return 'unknown';
}

async function track(id, timeoutMs, fetchHistory, now = () => performance.now(), wait = sleep) {
  if (!safeId(id) || !Number.isSafeInteger(timeoutMs) || timeoutMs < 1 || timeoutMs > 86400000) {
    throw new Error('Invalid tracking options');
  }
  const deadline = now() + timeoutMs;
  let attempts = 0;
  while (now() < deadline) {
    const remaining = Math.max(1, Math.ceil(deadline - now()));
    attempts++;
    let current;
    try { current = state(await fetchHistory(id, remaining), id); }
    catch { return { status: now() >= deadline ? 'timeout' : 'unavailable', attempts }; }
    if (now() >= deadline) break;
    if (current === 'completed' || current === 'failed' || current === 'unknown') return { status: current, attempts };
    await wait(Math.min(1000, Math.max(0, deadline - now())));
  }
  return { status: 'timeout', attempts };
}

async function main(args) {
  if (args.length < 3 || args.length > 4 || !args[0] || !/^\d+$/.test(args[2])) throw new Error('Usage');
  const [executable, id, timeout, config] = args;
  const result = await track(id, Number(timeout), async (promptId, remaining) => {
    const command = ['comfyui', 'history-item', '--comfyui-prompt-id', promptId];
    if (config !== undefined) command.push('--config', config);
    const { stdout } = await execute(executable, command, { shell: false, windowsHide: true,
      timeout: remaining, maxBuffer: 16 * 1024 * 1024 });
    return JSON.parse(stdout);
  });
  process.stdout.write(JSON.stringify(result) + '\n');
  process.exitCode = result.status === 'completed' ? 0 : 1;
}

if (require.main === module) main(process.argv.slice(2)).catch(() => {
  process.stderr.write('Invalid tracking options.\n');
  process.exitCode = 2;
});

module.exports = { state, track };
