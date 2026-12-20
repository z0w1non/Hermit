'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const http = require('node:http');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const execute = promisify(execFile);

test('compares installed CLIs against the same loopback responses', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE || !process.env.OLLAMA_TEST_EXECUTABLE || !process.env.CURL_TEST_EXECUTABLE
}, async () => {
  const requests = [];
  const models = { models: [{ name: 'fixture:latest', model: 'fixture:latest',
    modified_at: '2026-01-01T00:00:00Z', size: 1024, digest: '0123456789abcdef'.repeat(4),
    details: { format: 'gguf', family: 'fixture', families: ['fixture'], parameter_size: '1B', quantization_level: 'Q4' } }] };
  const server = http.createServer((req, res) => {
    requests.push([req.method, req.url]);
    if (req.url === '/') {
      res.writeHead(200, { 'Content-Type': 'text/plain' });
      res.end('Ollama is running');
      return;
    }
    if (req.url === '/api/version') {
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({ version: '0.12.0' }));
      return;
    }
    res.writeHead(req.url === '/api/tags' ? 200 : 404, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify(models));
  });
  try {
    await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
    const port = String(server.address().port);
    const host = 'http://127.0.0.1:' + port;
    const env = { ...process.env, OLLAMA_HOST: host, NO_PROXY: '127.0.0.1', no_proxy: '127.0.0.1' };
    const options = { env, timeout: 15000, windowsHide: true };
    const hermit = await execute(process.env.HERMIT_TEST_EXECUTABLE, [
      'models', 'list', '--config', '', '--backend', 'ollama', '--backend-host', '127.0.0.1', '--backend-port', port
    ], options);
    let peer;
    try { peer = await execute(process.env.OLLAMA_TEST_EXECUTABLE, ['list'], options); }
    catch { throw new Error('Peer CLI failed; loopback requests: ' + JSON.stringify(requests)); }
    const transfer = await execute(process.env.CURL_TEST_EXECUTABLE, ['--noproxy', '*', '--silent', '--show-error',
      '--fail', '--max-time', '10', host + '/api/tags'], options);
    assert.equal(JSON.parse(hermit.stdout).models[0].name, 'fixture:latest');
    assert.equal(peer.stdout.includes('fixture:latest'), true);
    assert.deepEqual(JSON.parse(transfer.stdout), models);
    assert.deepEqual(requests.filter(([, url]) => url === '/api/tags'), Array(3).fill(['GET', '/api/tags']));
    assert.ok(requests.every(([method, url]) => (method === 'GET' && ['/api/tags', '/api/version'].includes(url))
      || (method === 'HEAD' && url === '/')));
  } finally {
    await new Promise(resolve => server.close(resolve));
  }
});
