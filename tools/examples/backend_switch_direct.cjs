'use strict';

// Direct HTTP baseline for switching between Ollama and llama.cpp.
async function run({ backend, base, model, prompt }) {
    if (!['ollama', 'llama-cpp'].includes(backend)) throw new Error('Unsupported backend');
    const root = base.replace(/\/$/, '');
    const list = await fetch(root + (backend === 'ollama' ? '/api/tags' : '/v1/models'));
    if (!list.ok) throw new Error(`HTTP ${list.status}`);
    const catalog = await list.json();
    const models = backend === 'ollama' ? catalog?.models : catalog?.data;
    if (!Array.isArray(models) || !models.every(item => item && typeof (backend === 'ollama' ? item.name : item.id) === 'string'))
        throw new Error('Invalid model list');
    if (!models.some(item => (backend === 'ollama' ? item.name : item.id) === model))
        throw new Error('Model unavailable');
    const response = await fetch(root + '/v1/chat/completions', {
        method: 'POST', headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ model, messages: [{ role: 'user', content: prompt }], stream: false })
    });
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    const content = (await response.json()).choices?.[0]?.message?.content;
    if (typeof content !== 'string' || !content.trim()) throw new Error('Invalid chat response');
    return content;
}

if (require.main === module) {
    const [backend, base, model, prompt] = process.argv.slice(2);
    if (!backend || !base || !model || !prompt) {
        process.stderr.write('Usage: node backend_switch_direct.cjs <backend> <base-url> <model> <prompt>\n');
        process.exitCode = 2;
    } else run({ backend, base, model, prompt }).then(text => process.stdout.write(text + '\n'))
        .catch(error => { process.stderr.write(error.message + '\n'); process.exitCode = 1; });
}

module.exports = { run };
