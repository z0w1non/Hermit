'use strict';

// Compare model discovery and chat using the same local HTTP fixture.
const http = require('node:http');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { once } = require('node:events');
const { performance } = require('node:perf_hooks');
const execute = promisify(execFile);

async function compare(executable) {
  if (!executable) throw new Error('Provide the Hermit executable path');
  const requests = [];
  let scenario = 'success';
  const server = http.createServer(async (req, res) => {
    let body = '';
    for await (const chunk of req) body += chunk;
    const value = body ? JSON.parse(body) : undefined;
    requests.push([req.method, req.url, value]);
    const streaming = req.url === '/v1/chat/completions' && value?.stream && scenario !== 'http-error';
    res.writeHead(scenario === 'http-error' ? 503 : 200, { 'Content-Type': streaming ? 'text/event-stream' : 'application/json' });
    if (scenario === 'invalid-response') {
      res.end(streaming ? 'data: {invalid}\n\n' : '{invalid}');
      return;
    }
    if (streaming) {
      res.end('data: ' + JSON.stringify({ choices: [{ index: 0, delta: { role: 'assistant', content: 'hello' },
        finish_reason: null }] }) + '\n\ndata: ' + JSON.stringify({ choices: [{ index: 0, delta: {},
        finish_reason: 'stop' }] }) + '\n\ndata: [DONE]\n\n');
      return;
    }
    const data = req.url === '/api/tags'
      ? { models: [{ name: 'fixture', model: 'fixture', size: 1, digest: '0'.repeat(64),
        modified_at: '2026-01-01T00:00:00Z', details: {} }] }
      : req.url === '/v1/chat/completions'
        ? { id: 'fixture', object: 'chat.completion', choices: [{ index: 0,
          message: { role: 'assistant', content: 'hello' }, finish_reason: 'stop' }] }
        : { object: 'list', data: [{ id: 'fixture', object: 'model' }] };
    res.end(JSON.stringify(scenario === 'http-error' ? { error: 'fixture unavailable' } : data));
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const port = String(server.address().port);
  const report = [];
  try {
    for (const backend of ['ollama', 'llama-cpp']) {
      for (const operation of ['models', 'chat', 'stream']) {
      const chat = operation !== 'models';
      const path = chat ? '/v1/chat/completions' : backend === 'ollama' ? '/api/tags' : '/v1/models';
      const body = { model: 'fixture', messages: [{ role: 'user', content: 'hello' }], stream: operation === 'stream' };
      for (const condition of ['success', 'http-error', 'invalid-response']) {
        scenario = condition;
        for (const method of ['hermit', 'direct']) {
          const start = performance.now();
          const before = requests.length;
          let success, found = false;
          if (method === 'hermit') {
            try {
              const command = operation === 'models' ? ['models', 'list']
                : ['chat-completions', 'create', '--request-json', JSON.stringify(body)];
              const invocation = execute(executable, [...command, '--config', '', '--backend', backend,
                '--backend-host', '127.0.0.1', '--backend-port', port], { windowsHide: true, timeout: 15000 });
              invocation.child.stdin.end();
              const result = await invocation;
              success = true;
              found = safelyMatches(result.stdout, operation, backend);
            } catch (error) {
              if (typeof error.code !== 'number') throw error;
              success = false;
            }
          } else {
            const response = await fetch(`http://127.0.0.1:${port}${path}`, chat
              ? { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) } : {});
            success = response.ok;
            found = success && safelyMatches(await response.text(), operation, backend);
          }
          const calls = requests.slice(before).filter(([verb, route]) =>
            verb === (chat ? 'POST' : 'GET') && route === path);
          if (chat && calls.length && (calls[0][2].messages?.length !== 1
              || calls[0][2].messages[0].role !== 'user' || calls[0][2].messages[0].content !== 'hello'))
            throw new Error('Chat input changed');
          if ((condition === 'success' && (!success || !found)) || (condition === 'http-error' && success)
              || (condition === 'invalid-response' && (found
                || success !== (method === 'direct' || operation === 'chat'))) || calls.length !== 1)
            throw new Error(`Scenario failed: ${backend}/${method}/${condition}`);
          report.push({ backend, operation, method, scenario: condition, transport_success: success,
            valid_result: found, calls: calls.length,
            elapsed_ms: Math.round((performance.now() - start) * 100) / 100 });
        }
      }
      }
    }
    return report;
  } finally {
    await new Promise(resolve => server.close(resolve));
  }
}

function safelyMatches(output, operation, backend) {
  try { return matches(output, operation, backend); }
  catch { return false; }
}

function matches(output, operation, backend) {
  if (operation === 'stream') {
    const events = output.split(/\r?\n\r?\n/).filter(Boolean);
    const data = events.map(event => event.split('\n').find(line => line.startsWith('data:'))?.slice(5).trim());
    return data.at(-1) === '[DONE]' && data.slice(0, -1).map(item => JSON.parse(item).choices?.[0]?.delta?.content ?? '').join('') === 'hello';
  }
  const data = JSON.parse(output);
  return operation === 'chat' ? data.choices?.[0]?.message?.content === 'hello'
    : backend === 'ollama' ? data.models?.[0]?.name === 'fixture' : data.data?.[0]?.id === 'fixture';
}

if (require.main === module) compare(process.argv[2]).then(report => {
  process.stdout.write(JSON.stringify(report, null, 2) + '\n');
}).catch(error => {
  process.stderr.write(error.message + '\n');
  process.exitCode = 1;
});

module.exports = { compare };
