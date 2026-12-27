'use strict';

const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { performance } = require('node:perf_hooks');
const { StringDecoder } = require('node:string_decoder');
const execute = promisify(execFile);

// The caller supplies an already running, isolated local server.
function streamContent(text) {
  const frames = text.replace(/\r\n/g, '\n').split('\n\n').filter(Boolean);
  let content = '', finished = false, done = false;
  for (const frame of frames) {
    const data = frame.split('\n').filter(line => line.startsWith('data:')).map(line => line.slice(5).trimStart()).join('\n');
    if (!data) continue;
    if (done) throw new Error('Data after stream termination');
    if (data === '[DONE]') { done = true; continue; }
    const event = JSON.parse(data);
    if (event.error || !Array.isArray(event.choices)) throw new Error('Invalid stream event');
    for (const choice of event.choices) {
      if (choice.index !== 0 || finished) throw new Error('Invalid stream choice');
      if (typeof choice.delta?.content === 'string') content += choice.delta.content;
      if (choice.finish_reason != null) finished = true;
    }
  }
  if (!done || !finished) throw new Error('Incomplete chat stream');
  if (!content.trim()) throw new Error('Chat stream has no visible content');
  return content;
}

// Observe complete SSE frames as bytes arrive, including split UTF-8 characters.
function firstContentObserver(start, clock = () => performance.now()) {
  const decoder = new StringDecoder('utf8');
  let pending = '', first = null;
  function inspect(text) {
    pending += text;
    let boundary;
    while ((boundary = /\r?\n\r?\n/.exec(pending))) {
      const frame = pending.slice(0, boundary.index);
      pending = pending.slice(boundary.index + boundary[0].length);
      const data = frame.split(/\r?\n/).filter(line => line.startsWith('data:'))
        .map(line => line.slice(5).trimStart()).join('\n');
      if (first !== null || !data || data === '[DONE]') continue;
      try {
        const event = JSON.parse(data);
        if (event.choices?.some(choice => typeof choice.delta?.content === 'string' && choice.delta.content.length))
          first = clock() - start;
      } catch { /* Full stream validation reports malformed frames. */ }
    }
  }
  return { push: bytes => inspect(decoder.write(bytes)), finish: () => { inspect(decoder.end()); return first; } };
}

async function compare(executable, backend, port, model, repetitions = 3, streaming = false) {
  if (!executable || !['ollama', 'llama-cpp'].includes(backend) || !/^\d+$/.test(port)
      || Number(port) < 1 || Number(port) > 65535 || !model
      || !Number.isInteger(repetitions) || repetitions < 1 || repetitions > 10)
    throw new Error('Invalid arguments');
  const body = { model, messages: [{ role: 'user', content: 'Reply with one short word.' }],
    stream: streaming, max_tokens: streaming ? 128 : 16, temperature: 0 };
  if (streaming && backend === 'ollama') body.reasoning_effort = 'none';
  const rows = [];
  for (let iteration = -1; iteration < repetitions; iteration++) {
    for (const method of iteration % 2 ? ['direct', 'hermit'] : ['hermit', 'direct']) {
      const start = performance.now();
      const observer = streaming ? firstContentObserver(start) : null;
      let response;
      if (method === 'hermit') {
        const child = execute(executable, ['chat-completions', 'create', '--config', '', '--backend', backend,
          '--backend-host', '127.0.0.1', '--backend-port', String(port), '--request-json', JSON.stringify(body)],
        { timeout: 120000, windowsHide: true });
        child.child.stdin.end();
        if (observer) child.child.stdout.on('data', bytes => observer.push(bytes));
        const output = (await child).stdout;
        response = streaming ? { choices: [{ message: { content: streamContent(output) } }] } : JSON.parse(output);
      } else {
        const result = await fetch(`http://127.0.0.1:${port}/v1/chat/completions`, { method: 'POST',
          headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body),
          signal: AbortSignal.timeout(120000) });
        if (!result.ok) throw new Error('Backend HTTP failure');
        if (observer) {
          const chunks = [];
          for await (const chunk of result.body) {
            const bytes = Buffer.from(chunk);
            observer.push(bytes);
            chunks.push(bytes);
          }
          response = { choices: [{ message: { content: streamContent(Buffer.concat(chunks).toString('utf8')) } }] };
        } else response = await result.json();
      }
      if (typeof response.choices?.[0]?.message?.content !== 'string') throw new Error('Invalid chat response');
      const first = observer?.finish();
      if (observer && first === null) throw new Error('Missing first content timing');
      rows.push({ backend, method, stream: streaming, ...(observer ? { first_content_ms: Math.round(first * 100) / 100 } : {}),
        phase: iteration < 0 ? 'warmup' : 'measured',
        iteration: iteration + 1, elapsed_ms: Math.round((performance.now() - start) * 100) / 100 });
    }
  }
  return rows;
}

if (require.main === module) {
  const [executable, backend, port, model, mode] = process.argv.slice(2);
  if (mode && mode !== '--stream') { process.exitCode = 2; }
  else compare(executable, backend, port, model, 3, mode === '--stream').then(rows => process.stdout.write(JSON.stringify(rows, null, 2) + '\n'))
    .catch(error => {
      const safe = ['Data after stream termination', 'Invalid stream event', 'Invalid stream choice',
        'Incomplete chat stream', 'Chat stream has no visible content', 'Backend HTTP failure', 'Invalid chat response'];
      process.stderr.write('Live comparison failed' + (safe.includes(error.message) ? ': ' + error.message : '') + '.\n');
      process.exitCode = 1;
    });
}

module.exports = { compare, streamContent, firstContentObserver };
