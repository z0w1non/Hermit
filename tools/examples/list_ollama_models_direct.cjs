'use strict';

// Direct HTTP baseline for the Ollama model-list operation.
async function main() {
    const port = process.argv[2] || '11434';
    const response = await fetch(`http://127.0.0.1:${port}/api/tags`);
    if (!response.ok) {
        process.stderr.write(`HTTP ${response.status}\n`);
        return 1;
    }
    const result = await response.json();
    if (!Array.isArray(result.models)) {
        process.stderr.write('Invalid model list\n');
        return 1;
    }
    process.stdout.write(JSON.stringify(result) + '\n');
    return 0;
}

main().then(status => { process.exitCode = status; })
    .catch(() => { process.stderr.write('Request failed\n'); process.exitCode = 1; });
