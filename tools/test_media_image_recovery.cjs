'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const path = require('node:path');
const http = require('node:http');
const { once } = require('node:events');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const execute = promisify(execFile);

test('image recovery uses saved text without repeating generation or overwriting', {
  skip: !process.env.HERMIT_TEST_EXECUTABLE || !process.env.HERMIT_TEST_TEMP_DIRECTORY || process.platform !== 'win32'
}, async () => {
  const directory = await fs.mkdtemp(path.join(process.env.HERMIT_TEST_TEMP_DIRECTORY, 'image-recovery-'));
  const calls = [];
  let fail = true;
  const png = Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+aH1cAAAAASUVORK5CYII=', 'base64');
  const server = http.createServer(async (req, res) => {
    let body = '';
    for await (const chunk of req) body += chunk;
    calls.push([req.url, JSON.parse(body)]);
    res.writeHead(fail ? 503 : 200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify(fail ? {} : { images: [png.toString('base64')] }));
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  try {
    const base = `http://127.0.0.1:${server.address().port}`;
    const text = path.join(directory, 'description.txt');
    const output = path.join(directory, 'scene.png');
    const description = ' saved {{datetime}}\nscene ';
    await fs.writeFile(text, description);
    for (const method of ['direct', 'hermit']) {
      const args = method === 'direct'
        ? [process.execPath, [path.join(__dirname, 'examples/media_workflow_direct.cjs'), 'image', base, text, output]]
        : ['pwsh', ['-NoProfile', '-File', path.join(__dirname, 'examples/media_workflow_hermit.ps1'),
          '-Command', 'image', '-TextFile', text, '-ImageFile', output, '-Hermit', process.env.HERMIT_TEST_EXECUTABLE,
          '-DiffusionPort', String(server.address().port)]];
      const run = () => execute(...args, { timeout: 15000, windowsHide: true });
      const before = calls.length;
      fail = true;
      await assert.rejects(run());
      await assert.rejects(fs.access(output));
      fail = false;
      await run();
      assert.deepEqual(await fs.readFile(output), png);
      await assert.rejects(run());
      assert.equal(await fs.readFile(text, 'utf8'), description);
      assert.equal(calls.length - before, 2);
      assert.ok(calls.slice(before).every(([route, body]) => route === '/sdapi/v1/txt2img' && body.prompt === description));
      await fs.unlink(output);
    }
  } finally {
    await new Promise(resolve => server.close(resolve));
    await fs.rm(directory, { recursive: true, force: true });
  }
});
