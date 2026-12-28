'use strict';

// Explicit local execution of a user-supplied Hermit invocation matrix.
const fs = require('node:fs');
const { spawn } = require('node:child_process');
const { performance } = require('node:perf_hooks');

const id = value => typeof value === 'string' && /^[a-zA-Z0-9_.-]{1,80}$/.test(value);

function expandManifest(manifest) {
  if (!manifest || !Object.hasOwn(manifest, 'cases') && !Object.hasOwn(manifest, 'variants')) return manifest;
  if (Object.hasOwn(manifest, 'runs') || !Array.isArray(manifest.cases) || !manifest.cases.length
      || !Array.isArray(manifest.variants) || !manifest.variants.length
      || manifest.cases.length * manifest.variants.length > 10000) throw new Error('Invalid matrix');
  const validArgs = args => Array.isArray(args) && args.every(arg => typeof arg === 'string' && !arg.includes('\0'));
  const checkItems = items => {
    const ids = new Set();
    for (const item of items) {
      if (!item || !id(item.id) || ids.has(item.id) || !validArgs(item.args)) throw new Error('Invalid matrix item');
      ids.add(item.id);
    }
  };
  checkItems(manifest.cases);
  checkItems(manifest.variants);
  const runs = [];
  for (const variant of manifest.variants) {
    for (const item of manifest.cases) {
      runs.push({ case_id: item.id, variant: variant.id, format: variant.format, metrics: variant.metrics,
        timeout_ms: variant.timeout_ms, args: [...variant.args, ...item.args] });
    }
  }
  return { executable: manifest.executable, runs };
}

function validate(manifest) {
  if (!manifest || typeof manifest.executable !== 'string' || !manifest.executable || manifest.executable.includes('\0')
      || !Array.isArray(manifest.runs) || !manifest.runs.length || manifest.runs.length > 10000) {
    throw new Error('Invalid manifest');
  }
  const seen = new Set();
  for (const run of manifest.runs) {
    if (!run || !id(run.case_id) || !id(run.variant) || !['json', 'text', 'sse', 'ndjson'].includes(run.format)
        || !Array.isArray(run.args) || !run.args.every(arg => typeof arg === 'string' && !arg.includes('\0'))
        || (run.timeout_ms !== undefined && (!Number.isSafeInteger(run.timeout_ms) || run.timeout_ms < 1 || run.timeout_ms > 2147483647))
        || (run.metrics !== undefined && (!['openai-chat', 'openai-responses', 'ollama'].includes(run.metrics)
          || run.format === 'text' || (run.format === 'ndjson' && run.metrics !== 'ollama')
          || (run.format === 'sse' && run.metrics === 'ollama')))) {
      throw new Error('Invalid run');
    }
    const key = JSON.stringify([run.case_id, run.variant]);
    if (seen.has(key)) throw new Error('Duplicate run');
    seen.add(key);
  }
}

function extractStreamMetrics(text, format) {
  const result = { metrics: {} };
  if (!format) return result;
  for (const event of text.split(/\r?\n\r?\n/)) {
    const data = event.split(/\r?\n/).filter(line => line.startsWith('data:'))
      .map(line => line.slice(5).replace(/^ /, '')).join('\n');
    if (!data || data === '[DONE]') continue;
    let value;
    try { value = JSON.parse(data); } catch { continue; }
    if (format === 'openai-responses') value = value?.response ?? value;
    const extracted = extractMetrics(value, format);
    Object.assign(result.metrics, extracted.metrics);
    if (extracted.finish_reason) result.finish_reason = extracted.finish_reason;
  }
  return result;
}

function extractMetrics(result, format) {
  if (!format || !result || typeof result !== 'object') return {};
  if (format === 'ollama') {
    if (result.done !== true) return { metrics: {} };
    const metrics = {};
    for (const [source, name] of [['prompt_eval_count', 'server_input_tokens'], ['eval_count', 'server_output_tokens'],
      ['prompt_eval_cached_count', 'server_cached_input_tokens']]) {
      const value = result[source];
      if (Number.isSafeInteger(value) && value >= 0) metrics[name] = value;
    }
    for (const [source, name] of [['total_duration', 'server_duration_ms'], ['load_duration', 'server_load_ms'],
      ['eval_duration', 'server_output_ms']]) {
      const value = result[source];
      if (Number.isSafeInteger(value) && value >= 0) metrics[name] = value / 1000000;
    }
    const reason = result.done_reason;
    return { metrics, ...(typeof reason === 'string' ? { finish_reason: ['stop', 'length'].includes(reason) ? reason : 'other' } : {}) };
  }
  const usage = result.usage;
  const fields = format === 'openai-chat'
    ? ['prompt_tokens', 'completion_tokens'] : ['input_tokens', 'output_tokens'];
  const metrics = {};
  for (const [index, name] of ['server_input_tokens', 'server_output_tokens'].entries()) {
    const value = usage?.[fields[index]];
    if (Number.isSafeInteger(value) && value >= 0) metrics[name] = value;
  }
  const details = format === 'openai-chat'
    ? [['prompt_tokens_details', 'cached_tokens', 'server_cached_input_tokens'],
      ['completion_tokens_details', 'reasoning_tokens', 'server_reasoning_tokens']]
    : [['input_tokens_details', 'cached_tokens', 'server_cached_input_tokens'],
      ['output_tokens_details', 'reasoning_tokens', 'server_reasoning_tokens']];
  const total = usage?.total_tokens;
  if (Number.isSafeInteger(total) && total >= 0) metrics.server_total_tokens = total;
  for (const [group, field, name] of details) {
    const value = usage?.[group]?.[field];
    if (Number.isSafeInteger(value) && value >= 0) metrics[name] = value;
  }
  const reason = format === 'openai-chat' ? result.choices?.[0]?.finish_reason : undefined;
  const known = ['stop', 'length', 'tool_calls', 'content_filter'];
  return { metrics, ...(typeof reason === 'string' ? { finish_reason: known.includes(reason) ? reason : 'other' } : {}) };
}

function extractNdjsonMetrics(text) {
  let result = { metrics: {} };
  for (const line of text.split(/\r?\n/)) {
    if (!line.trim()) continue;
    let value;
    try { value = JSON.parse(line); } catch { return { metrics: {} }; }
    if (value?.done === true) result = extractMetrics(value, 'ollama');
  }
  return result;
}

function collect(executable, run) {
  return new Promise(resolve => {
    const start = performance.now();
    let first;
    let size = 0;
    let failed = false;
    let failureKind;
    const chunks = [];
    const child = spawn(executable, run.args, { shell: false, windowsHide: true, stdio: ['ignore', 'pipe', 'ignore'] });
    let forceKill;
    const stop = kind => {
      if (failed) return;
      failed = true;
      failureKind = kind;
      child.kill();
      // Descendants may inherit stdout and keep the close event pending.
      child.stdout.destroy();
      forceKill = setTimeout(() => child.kill('SIGKILL'), 1000);
    };
    const timer = run.timeout_ms === undefined ? undefined : setTimeout(() => stop('timeout'), run.timeout_ms);
    child.stdout.on('data', chunk => {
      if (first === undefined) first = performance.now() - start;
      size += chunk.length;
      if (size > 16 * 1024 * 1024) {
        stop('output_limit');
      } else if (!failed) chunks.push(chunk);
    });
    child.on('error', () => { failed = true; failureKind ??= 'launch'; });
    child.on('close', (code, signal) => {
      clearTimeout(timer);
      clearTimeout(forceKill);
      const metrics = { client_duration_ms: performance.now() - start };
      if (first !== undefined) metrics.client_first_output_ms = first;
      const result = { case_id: run.case_id, variant: run.variant, status: 'error', metrics };
      if (!failed && code === 0) {
        try {
          const bytes = Buffer.concat(chunks);
          const output = ['json', 'ndjson', 'sse'].includes(run.format)
            ? new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(bytes) : bytes.toString('utf8');
          if (run.format === 'ndjson') {
            const lines = output.split(/\r?\n/).filter(line => line.trim());
            if (!lines.length) throw new Error('Empty NDJSON');
            for (const line of lines) JSON.parse(line);
          }
          result.output = run.format === 'json' ? JSON.parse(output) : output;
          const extracted = run.format === 'sse' ? extractStreamMetrics(output, run.metrics)
            : run.format === 'ndjson' && run.metrics === 'ollama' ? extractNdjsonMetrics(output)
              : extractMetrics(result.output, run.metrics);
          Object.assign(result.metrics, extracted.metrics);
          if (extracted.finish_reason) result.finish_reason = extracted.finish_reason;
          result.status = 'ok';
        } catch { failureKind = 'invalid_output'; }
      }
      if (result.status === 'error') {
        result.failure_kind = failureKind ?? (signal ? 'terminated'
          : code === 2 ? 'usage' : code === 1 ? 'runtime' : code === 70 ? 'internal' : 'exit');
      }
      resolve(result);
    });
  });
}

async function main(args) {
  if (args.length !== 2) throw new Error('Usage');
  if (fs.statSync(args[0]).size > 16 * 1024 * 1024) throw new Error('Manifest too large');
  const manifest = expandManifest(JSON.parse(fs.readFileSync(args[0], 'utf8')));
  validate(manifest);
  const fd = fs.openSync(args[1], 'wx');
  try {
    for (const run of manifest.runs) {
      const result = await collect(manifest.executable, run);
      fs.writeSync(fd, JSON.stringify(result) + '\n');
      if (result.status !== 'ok') process.exitCode = 1;
    }
  } finally { fs.closeSync(fd); }
}

if (require.main === module) {
  main(process.argv.slice(2)).catch(() => {
    process.stderr.write('Collection failed or invalid input.\n');
    process.exitCode = 2;
  });
}

module.exports = { validate, collect, extractMetrics, extractStreamMetrics, extractNdjsonMetrics, expandManifest };
