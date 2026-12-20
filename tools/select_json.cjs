'use strict';

const { select, pointer, missing } = require('./evaluate_results.cjs');

async function main(args) {
  const [path, mode = 'json'] = args;
  if (args.length < 1 || args.length > 2 || !pointer(path) || !['json', 'jsonl'].includes(mode)) throw new Error();
  const chunks = [];
  let size = 0;
  for await (const chunk of process.stdin) {
    size += chunk.length;
    if (size > 16 * 1024 * 1024) throw new Error();
    chunks.push(chunk);
  }
  const input = Buffer.concat(chunks).toString('utf8');
  const documents = mode === 'json' ? [input] : input.split(/\r?\n/).filter(line => line.trim());
  const output = documents.map(document => {
    const value = select(JSON.parse(document), path);
    if (value === missing) throw new Error();
    return JSON.stringify(value);
  });
  if (output.length) process.stdout.write(output.join('\n') + '\n');
}

if (require.main === module) main(process.argv.slice(2)).catch(() => {
  process.stderr.write('Invalid JSON input, pointer or usage.\n');
  process.exitCode = 2;
});
