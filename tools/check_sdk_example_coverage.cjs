const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const read = file => fs.readFileSync(path.join(root, file), "utf8");
const reference = read("docs/DLL_OPERATION_REFERENCE.md");
const examples = read("library/examples/requests.jsonl").trim().split(/\r?\n/).map(JSON.parse);
const section = reference.split("## parameters の field")[0];
const backends = ["text-generation-webui", "koboldcpp", "lm-studio", "vllm", "llama-cpp",
    "ollama", "style-bert-vits2", "stable-diffusion-webui", "comfyui"];
const pairs = new Set();
for (const line of section.split(/\r?\n/)) {
    const match = line.match(/^\| `([a-z0-9-]+)` \| ([^|]+) \|/);
    if (!match) continue;
    const [, operation, names] = match;
    const selected = names === "全 backend" ? backends :
        names === "comfyui 以外" ? backends.filter(b => b !== "comfyui") : names.split("、");
    if (operation === "lora") selected.push("llama-cpp");
    for (const backend of selected) {
        if (!backends.includes(backend)) throw new Error("Unknown backend " + backend);
        pairs.add(backend + "/" + operation);
    }
}
const provided = new Set(examples.map(r => r.backend + "/" + r.operation));
const missing = [...pairs].filter(pair => !provided.has(pair));
const extra = [...provided].filter(pair => !pairs.has(pair));
if (missing.length || extra.length) throw new Error(JSON.stringify({ missing, extra }));
const { load } = require("../library/validate.cjs");
const routes = load("index.json").routes;
const indexedPairs = new Set(routes.map(r => r.backend + "/" + r.operation));
if (indexedPairs.size !== pairs.size || [...pairs].some(pair => !indexedPairs.has(pair)))
    throw new Error("SDK contract routes differ from the operation reference");
let actionCount = 0;
for (const route of routes) {
    const routeExamples = examples.filter(r => r.backend === route.backend && r.operation === route.operation);
    const advice = effect => effect === "read_only" ? "retry_if_still_needed" : "inspect_state_before_retry";
    if (route.retry_advice !== advice(route.effects))
        throw new Error("Invalid retry advice " + route.backend + "/" + route.operation);
    if (!["required", "operation_dependent", "unused"].includes(route.callback))
        throw new Error("Invalid callback contract " + route.backend + "/" + route.operation);
    if (route.callback === "operation_dependent" && !routeExamples.some(r => r.body?.stream === true
        || r.body?.stream_format === "audio" || r.body?.stream_format === "sse"))
        throw new Error("Missing streaming example " + route.backend + "/" + route.operation);
    for (const action of route.actions) {
        ++actionCount;
        if (!route.action_effects?.[action] || route.action_retry_advice?.[action] !== advice(route.action_effects[action]))
            throw new Error("Missing action retry guidance " + route.backend + "/" + route.operation + "/" + action);
        if (!routeExamples.some(r => r.action === action ||
            (route.operation === "kc-generation" && action === "check" && !r.action)))
            throw new Error("Missing action example " + route.backend + "/" + route.operation + "/" + action);
    }
    for (const example of routeExamples) {
        if (route.actions.length && example.action && !route.actions.includes(example.action))
            throw new Error("Unknown example action " + route.backend + "/" + route.operation + "/" + example.action);
    }
}
console.log(`SDK examples cover ${pairs.size} operation/backend pairs and ${actionCount} actions across ${examples.length} requests.`);
