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
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "style-bert-vits2" && r.operation === "request");
        route.path_method_effects["/api/models_info"].GET = "may_change_server_state";
    });
    if (!compare(false).includes("/api/models_info/GET effect changed"))
        throw new Error("Missing path effect diagnostic");
    fs.copyFileSync(path.join(contracts, "index.json"), path.join(temporary, "index.json"));
    // The common result is output, so a weaker candidate guarantee is a break.
    change("common.json", common => { common.$defs.result.required.push("extra"); });
    if (!compare(false).includes("result/response/required weakened"))
        throw new Error("Missing common result guarantee diagnostic");
    fs.copyFileSync(path.join(contracts, "common.json"), path.join(temporary, "common.json"));
    change("common.json", common => { common.$defs.result.properties.http_status.maximum = 999; });
    compare(true);
    fs.copyFileSync(path.join(contracts, "common.json"), path.join(temporary, "common.json"));
    change("common.json", common => {
        const status = common.$defs.result.properties.http_status;
        status.exclusiveMaximum = status.maximum;
        delete status.maximum;
    });
    if (!compare(false).includes("exclusiveMaximum weakened"))
        throw new Error("Missing inclusive response endpoint diagnostic");
    fs.copyFileSync(path.join(contracts, "common.json"), path.join(temporary, "common.json"));
    change("common.json", common => {
        const timeout = common.$defs.request.properties.connect_timeout;
        delete timeout.minimum;
        timeout.exclusiveMinimum = 0;
    });
    if (!compare(false).includes("minimum narrowed")) throw new Error("Missing input endpoint diagnostic");
    fs.copyFileSync(path.join(contracts, "common.json"), path.join(temporary, "common.json"));
    // Removing a conjunction from the baseline exposes narrowing in the current contract.
    change("ollama.json", schema => {
        const route = schema.oneOf.find(rule => rule.properties.operation.const === "messages");
        delete route.allOf;
    });
    if (!compare(false).includes("allOf added")) throw new Error("Missing applicator change diagnostic");
    fs.copyFileSync(path.join(contracts, "ollama.json"), path.join(temporary, "ollama.json"));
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
    change("ollama.json", schema => { schema.oneOf[0].properties.operation.default = "account"; });
    if (!compare(false).includes("default")) throw new Error("Missing default change diagnostic");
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
    // The baseline used the default schema for an existing action or path.
    // A candidate specialization must preserve that earlier response contract.
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "llama-cpp" && r.operation === "lora");
        const action = Object.keys(route.action_response_schemas)[0];
        route.response_schema = { type: "object", required: ["old_field"], properties: { old_field: { type: "string" } } };
        delete route.action_response_schemas[action];
    });
    if (!compare(false).includes("/response/required weakened"))
        throw new Error("Missing specialized action response diagnostic");
    fs.copyFileSync(path.join(contracts, "index.json"), path.join(temporary, "index.json"));
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "lm-studio" && r.operation === "models");
        delete route.path_response_schemas[Object.keys(route.path_response_schemas)[0]];
        route.response_schema = { type: "object", required: ["old_field"], properties: { old_field: { type: "string" } } };
    });
    if (!compare(false).includes("/response/required weakened"))
        throw new Error("Missing specialized path response diagnostic");
    fs.copyFileSync(path.join(contracts, "index.json"), path.join(temporary, "index.json"));
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "style-bert-vits2" && r.operation === "request");
        route.path_request_schemas["/api/synthesis"].properties.speed = { type: "number", minimum: 0 };
    });
    if (!compare(false).includes("/api/synthesis/request"))
        throw new Error("Missing specialized path request diagnostic");
    fs.copyFileSync(path.join(contracts, "index.json"), path.join(temporary, "index.json"));
    change("index.json", index => {
        const route = index.routes.find(r => r.backend === "style-bert-vits2" && r.operation === "request");
        delete route.path_request_schemas["/api/synthesis"];
    });
    if (!compare(false).includes("/api/synthesis/request added constraint"))
        throw new Error("Missing newly specialized path request diagnostic");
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
