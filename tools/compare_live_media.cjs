'use strict';
const fs = require('node:fs/promises');
const path = require('node:path');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const { performance } = require('node:perf_hooks');
const direct = require('./examples/media_workflow_direct.cjs');
const execute = promisify(execFile);

async function compare(executable, llamaPort, diffusionPort, voicePort, model, parent, repetitions = 3) {
  if (!executable || !model || !parent || [llamaPort, diffusionPort, voicePort].some(
    port => !/^\d+$/.test(String(port)) || Number(port) < 1 || Number(port) > 65535)
    || !Number.isInteger(Number(repetitions)) || Number(repetitions) < 1 || Number(repetitions) > 10) throw new Error('Invalid arguments');
  const dir = await fs.mkdtemp(path.join(parent, 'live-media-'));
  const base = port => `http://127.0.0.1:${port}`;
  // The isolated Style-Bert-VITS2 server defaults to a 100-character input limit.
  const prompt = 'Reply exactly with this sentence and nothing else: A quiet forest.';
  // Both paths use the same bounded text because the isolated voice server limits input length.
  const boundedDescription = text => {
    let end = Math.min(text.length, 100);
    if (end && /[\uD800-\uDBFF]/.test(text[end - 1])) --end;
    return text.slice(0, end);
  };
  const rows = [];
  let stage = 'initialization';
  try {
    for (let iteration = -1; iteration < Number(repetitions); ++iteration) {
      for (const method of iteration % 2 ? ['hermit-powershell', 'direct'] : ['direct', 'hermit-powershell']) {
      stage = method + '/text';
      const name = method + '-' + (iteration + 1);
      const text = path.join(dir, name + '.txt'), image = path.join(dir, name + '.png'), audio = path.join(dir, name + '.wav');
      const start = performance.now();
      if (method === 'direct') {
        const description = boundedDescription(await direct.describe(base(llamaPort), model, prompt));
        await fs.writeFile(text, description, { flag: 'wx' });
        stage = method + '/image';
        await direct.image(base(diffusionPort), description, image, { steps: 2, width: 256, height: 256 });
        stage = method + '/audio';
        await direct.audio(base(voicePort), description, audio);
      } else {
        stage = method + '/workflow';
        const invocation = execute('pwsh', ['-NoProfile', '-File', path.join(__dirname, 'examples/media_workflow_hermit.ps1'),
          '-Command', 'generate', '-Hermit', executable, '-LlamaPort', String(llamaPort), '-DiffusionPort', String(diffusionPort),
          '-VoicePort', String(voicePort), '-ImageSteps', '2', '-ImageWidth', '256', '-ImageHeight', '256',
          '-MaxDescriptionLength', '100',
          '-Model', model, '-Prompt', prompt,
          '-TextFile', text, '-ImageFile', image, '-AudioFile', audio], { timeout: 900000, windowsHide: true });
        invocation.child.stdin.end();
        await invocation;
      }
      stage = method + '/artifacts';
      const description = await fs.readFile(text, 'utf8');
      const png = await fs.readFile(image), wav = await fs.readFile(audio);
      if (!description.trim() || !png.subarray(0, 8).equals(Buffer.from([137,80,78,71,13,10,26,10]))
          || wav.toString('ascii', 0, 4) !== 'RIFF' || wav.toString('ascii', 8, 12) !== 'WAVE') throw new Error('Invalid artifacts');
      rows.push({ method, phase: iteration < 0 ? 'warmup' : 'measured', iteration: iteration + 1,
        text_bytes: Buffer.byteLength(description), image_bytes: png.length, audio_bytes: wav.length,
        elapsed_ms: Math.round((performance.now() - start) * 100) / 100 });
      }
    }
    return rows;
  } catch (error) {
    const status = /^HTTP \d{3}$/.test(error.message) ? ' (' + error.message + ')' : '';
    throw new Error('Failed at ' + stage + status);
  } finally { await fs.rm(dir, { recursive: true, force: true }); }
}
if (require.main === module) compare(...process.argv.slice(2)).then(rows => process.stdout.write(JSON.stringify(rows, null, 2) + '\n'))
  .catch(error => { process.stderr.write(error.message + '\n'); process.exitCode = 1; });
module.exports = { compare };
