'use strict';

const fs = require('node:fs');
const path = require('node:path');
const root = path.resolve(__dirname, '..');
const count = text => text.split(/\r?\n/).filter(line => line.trim() && !/^\s*(#|\/\/)/.test(line)).length;
const tutorial = fs.readFileSync(path.join(root, 'docs/MEDIA_WORKFLOW_TUTORIAL.md'), 'utf8');
const blocks = [...tutorial.matchAll(/```powershell\r?\n([\s\S]*?)```/g)].map(match => match[1]);
if (blocks.length !== 2) throw new Error('Expected generation and recovery examples');
const direct = fs.readFileSync(path.join(root, 'tools/examples/media_workflow_direct.cjs'), 'utf8');
const hermit = fs.readFileSync(path.join(root, 'tools/examples/media_workflow_hermit.ps1'), 'utf8');
process.stdout.write(JSON.stringify({
  hermit_generation: count(blocks[0]), hermit_recovery: count(blocks[1]),
  direct_complete_example: count(direct),
  hermit_complete_example: count(hermit),
  note: 'Direct example includes reusable HTTP, validation, file protection and command dispatch. Languages and scope differ.'
}, null, 2) + '\n');
