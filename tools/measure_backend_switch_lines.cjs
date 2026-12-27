'use strict';

const fs = require('node:fs');
const path = require('node:path');
const count = name => fs.readFileSync(path.join(__dirname, 'examples', name), 'utf8')
    .split(/\r?\n/).filter(line => line.trim() && !/^\s*(#|\/\/)/.test(line)).length;
process.stdout.write(JSON.stringify({
    hermit_powershell: count('backend_switch_hermit.ps1'),
    direct_http_javascript: count('backend_switch_direct.cjs'),
    note: 'Includes argument handling and catalog checks. Languages and runtime dependencies differ.'
}, null, 2) + '\n');
