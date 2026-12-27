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
    change("ollama.json", schema => { schema.oneOf[0].description = "Documentation clarification"; });
    compare(true);
    fs.copyFileSync(path.join(contracts, "ollama.json"), path.join(temporary, "ollama.json"));
    change("ollama.json", schema => schema.oneOf.reverse());
    compare(true);
    fs.copyFileSync(path.join(contracts, "ollama.json"), path.join(temporary, "ollama.json"));
    change("ollama.json", schema => {
        function reorder(value) {
            if (!value || typeof value !== "object") return;
            if (Array.isArray(value.anyOf)) value.anyOf.reverse();
            for (const child of Object.values(value)) reorder(child);
        }
        reorder(schema);
    });
    compare(true);
    fs.copyFileSync(path.join(contracts, "ollama.json"), path.join(temporary, "ollama.json"));
    change("ollama.json", schema => { schema.oneOf.find(rule => rule.required?.includes("action")).required = []; });
    if (!compare(false).includes("required narrowed"))
        throw new Error("Missing request narrowing diagnostic");
    fs.copyFileSync(path.join(contracts, "ollama.json"), path.join(temporary, "ollama.json"));
    // Unknown properties were accepted by this open baseline. Giving one of
    // them a type can reject requests that previously validated.
    change("ollama.json", schema => {
        const parameters = schema.oneOf.find(rule => rule.properties?.parameters?.properties).properties.parameters;
        delete parameters.properties;
        delete parameters.additionalProperties;
    });
    if (!compare(false).includes("added constraint"))
        throw new Error("Missing open request property narrowing diagnostic");
    fs.copyFileSync(path.join(contracts, "ollama.json"), path.join(temporary, "ollama.json"));
    // A stronger baseline guarantee must not be weakened by the candidate.
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "ollama" && r.operation === "compact");
        route.response_schema.properties.output.maxItems = 0;
    });
    if (!compare(false).includes("response")) throw new Error("Missing response diagnostic");
    fs.copyFileSync(path.join(contracts, "index.json"), path.join(temporary, "index.json"));
    // A baseline that permits more values than the candidate is a valid response refinement.
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "ollama" && r.operation === "compact");
        route.response_schema.properties.output.maxItems = 10;
        route.response_schema.required = route.response_schema.required.filter(key => key !== "output");
    });
    compare(true);
    fs.copyFileSync(path.join(contracts, "index.json"), path.join(temporary, "index.json"));
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "vllm" && r.operation === "lora");
        delete route.action_response_schemas.load;
        route.action_response_forms.load = "raw_text";
    });
    compare(true);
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
