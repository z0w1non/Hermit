const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawnSync } = require("node:child_process");
const root = path.resolve(__dirname, "..");
const contracts = path.join(root, "library/contracts");
const temporary = fs.mkdtempSync(path.join(os.tmpdir(), "hermit-contract-test-"));
const names = fs.readdirSync(contracts).filter(name => name.endsWith(".json"));
function compare(expected) {
    const result = spawnSync(process.execPath, [path.join(__dirname, "check_sdk_compatibility.cjs"), temporary],
        { encoding: "utf8" });
    if (result.error || (result.status === 0) !== expected)
        throw new Error("Unexpected compatibility result " + result.status + " " + result.stderr);
    return result.stderr;
}
function change(name, mutate) {
    const file = path.join(temporary, name);
    const value = JSON.parse(fs.readFileSync(file, "utf8"));
    mutate(value);
    fs.writeFileSync(file, JSON.stringify(value));
}
try {
    for (const name of names) fs.copyFileSync(path.join(contracts, name), path.join(temporary, name));
    compare(true);
    change("ollama.json", schema => schema.oneOf.reverse());
    compare(true);
    change("ollama.json", schema => { schema.oneOf.find(rule => rule.required?.includes("action")).required = []; });
    if (!compare(false).includes("required narrowed"))
        throw new Error("Missing request narrowing diagnostic");
    fs.copyFileSync(path.join(contracts, "ollama.json"), path.join(temporary, "ollama.json"));
    // A stronger baseline guarantee must not be weakened by the candidate.
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "ollama" && r.operation === "compact");
        route.response_schema.properties.output.maxItems = 0;
    });
    if (!compare(false).includes("response")) throw new Error("Missing response diagnostic");
    fs.copyFileSync(path.join(contracts, "index.json"), path.join(temporary, "index.json"));
    change("abi-v1.json", abi => { abi.hermit_result_v1 = ["changed"]; });
    if (!compare(false).includes("C ABI")) throw new Error("Missing ABI diagnostic");
    console.log("SDK compatibility integration tests passed.");
} finally {
    for (const name of names) {
        const file = path.join(temporary, name);
        if (fs.existsSync(file)) fs.unlinkSync(file);
    }
    fs.rmdirSync(temporary);
}
