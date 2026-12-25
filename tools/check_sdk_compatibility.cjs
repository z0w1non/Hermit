const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const read = file => JSON.parse(fs.readFileSync(file, "utf8"));
const current = path.join(root, "library/contracts");
// Compare a published contracts directory with the current release candidate.
function differences(previous, next, location = "$") {
    const issues = [];
    if (!previous || !next || typeof previous !== "object" || typeof next !== "object") {
        if (JSON.stringify(previous) !== JSON.stringify(next)) issues.push(location + " changed");
        return issues;
    }
    if (Array.isArray(previous)) {
        if (!Array.isArray(next)) return [location + " alternatives changed"];
        if (previous.length !== next.length) issues.push(location + " alternatives changed");
        for (let i = 0; i < Math.min(previous.length, next.length); ++i)
            issues.push(...differences(previous[i], next[i], location + "/" + i));
        return issues;
    }
    for (const key of Object.keys(previous)) {
        if (!(key in next)) issues.push(location + "/" + key + " removed");
        else if (["required", "enum"].includes(key) && Array.isArray(previous[key]) && Array.isArray(next[key])) {
            const removed = previous[key].filter(v => !next[key].includes(v));
            const added = next[key].filter(v => !previous[key].includes(v));
            if ((key === "enum" && removed.length) || (key === "required" && added.length))
                issues.push(location + "/" + key + " narrowed");
        } else issues.push(...differences(previous[key], next[key], location + "/" + key));
    }
    for (const key of Object.keys(next)) {
        if (!(key in previous) && ["required", "minimum", "maximum", "minLength", "maxLength", "minItems", "maxItems",
            "minProperties", "maxProperties", "pattern", "contentEncoding", "const", "enum", "not", "if", "additionalProperties"].includes(key))
            issues.push(location + "/" + key + " added");
    }
    for (const key of ["minimum", "minLength", "minItems", "minProperties"])
        if (typeof previous[key] === "number" && typeof next[key] === "number" && next[key] > previous[key])
            issues.push(location + "/" + key + " narrowed");
    for (const key of ["maximum", "maxLength", "maxItems", "maxProperties"])
        if (typeof previous[key] === "number" && typeof next[key] === "number" && next[key] < previous[key])
            issues.push(location + "/" + key + " narrowed");
    for (const key of ["type", "const", "default"])
        if (!(key in previous) && key in next && key !== "default") issues.push(location + "/" + key + " added");
    return issues;
}
// Consumers rely on response fields remaining present and on the documented
// set of possible values. Check output widening as well as input narrowing.
function responseDifferences(previous, next, location = "$") {
    const issues = differences(previous, next, location);
    function inspect(a, b, at) {
        if (!a || !b || typeof a !== "object" || typeof b !== "object") return;
        if (Array.isArray(a)) {
            if (Array.isArray(b)) a.forEach((value, i) => inspect(value, b[i], at + "/" + i));
            return;
        }
        if (Array.isArray(a.required) && (!Array.isArray(b.required)
            || a.required.some(key => !b.required.includes(key)))) issues.push(at + "/required weakened");
        if (Array.isArray(a.enum) && (!Array.isArray(b.enum)
            || b.enum.some(value => !a.enum.includes(value)))) issues.push(at + "/enum widened");
        for (const key of ["minimum", "minLength", "minItems", "minProperties"])
            if (typeof a[key] === "number" && (b[key] === undefined || b[key] < a[key]))
                issues.push(at + "/" + key + " weakened");
        for (const key of ["maximum", "maxLength", "maxItems", "maxProperties"])
            if (typeof a[key] === "number" && (b[key] === undefined || b[key] > a[key]))
                issues.push(at + "/" + key + " weakened");
        if (a.additionalProperties === false && b.additionalProperties !== false)
            issues.push(at + "/additionalProperties widened");
        for (const key of Object.keys(a)) inspect(a[key], b[key], at + "/" + key);
    }
    inspect(previous, next, location);
    return [...new Set(issues)];
}
// Backend schemas use oneOf to enumerate operations. Their order is not part
// of the public contract, and new operations may be inserted anywhere.
function backendDifferences(previous, next, location) {
    if (!Array.isArray(previous.oneOf) || !Array.isArray(next.oneOf))
        return [location + "/oneOf missing"];
    const issues = differences({ ...previous, oneOf: undefined }, { ...next, oneOf: undefined }, location);
    const operations = new Map();
    for (const rule of next.oneOf) {
        const operation = rule.properties?.operation?.const;
        if (!operation || operations.has(operation)) issues.push(location + "/duplicate or missing operation");
        else operations.set(operation, rule);
    }
    const seen = new Set();
    for (const rule of previous.oneOf) {
        const operation = rule.properties?.operation?.const;
        if (!operation || seen.has(operation)) { issues.push(location + "/invalid baseline operation"); continue; }
        seen.add(operation);
        const target = operations.get(operation);
        if (!target) issues.push(location + "/" + operation + " removed");
        else issues.push(...differences(rule, target, location + "/" + operation));
    }
    return issues;
}
const a = { type: "object", required: ["a"], properties: { a: { type: "string", enum: ["x", "y"] } } };
const b = { type: "object", required: ["a", "b"], properties: { a: { type: "string", enum: ["x"] } } };
if (differences(a, b).length !== 2 || differences(a, a).length) throw new Error("Compatibility self-test failed");
if (!differences({ minimum: 1 }, { minimum: 2 }).length ||
    !differences({ maximum: 5 }, { maximum: 4 }).length ||
    !differences({ type: "array" }, { type: "array", minItems: 1 }).length ||
    !differences({ maxItems: 5 }, { maxItems: 4 }).length ||
    !differences({ type: "string" }, { type: "integer" }).length)
    throw new Error("Compatibility boundary self-test failed");
if (!differences({ anyOf: [{ type: "string" }] }, { anyOf: {} }).length)
    throw new Error("Compatibility alternative self-test failed");
if (!differences({ type: "string" }, { type: "string", contentEncoding: "base64" }).length)
    throw new Error("Compatibility encoding self-test failed");
const operationRule = operation => ({ properties: { operation: { const: operation } } });
const backendRule = (...operations) => ({ oneOf: operations.map(operationRule) });
if (backendDifferences(backendRule("a", "b"), backendRule("b", "c", "a"), "test").length ||
    !backendDifferences(backendRule("a", "b"), backendRule("a"), "test").length ||
    !backendDifferences(backendRule("a"), backendRule("a", "a"), "test").length)
    throw new Error("Backend operation compatibility self-test failed");
const sampleBackend = read(path.join(current, "ollama.json"));
const reorderedBackend = structuredClone(sampleBackend);
reorderedBackend.oneOf.reverse();
const narrowedBackend = structuredClone(sampleBackend);
narrowedBackend.oneOf[0].required.push("new_required_field");
if (backendDifferences(sampleBackend, reorderedBackend, "ollama").length ||
    !backendDifferences(sampleBackend, narrowedBackend, "ollama").length)
    throw new Error("Published backend schema self-test failed");
for (const [oldRule, newRule] of [
    [{ required: ["id"] }, { required: [] }],
    [{ enum: ["ok"] }, { enum: ["ok", "unknown"] }],
    [{ type: "integer", minimum: 1 }, { type: "integer", minimum: 0 }],
    [{ type: "array", maxItems: 2 }, { type: "array", maxItems: 3 }]
]) if (!responseDifferences(oldRule, newRule).length)
    throw new Error("Response compatibility self-test failed");
const baseline = process.argv[2];
const { declarations } = require("./sdk_abi_contract.cjs");
const currentAbi = declarations(fs.readFileSync(path.join(root, "library/include/hermit/abi.h"), "utf8"));
const generatedAbi = read(path.join(current, "abi-v1.json"));
if (JSON.stringify(generatedAbi) !== JSON.stringify(currentAbi)) throw new Error("Stale C ABI contract");
if (!differences(currentAbi, { ...currentAbi, hermit_result_v1: ["changed"] }).length)
    throw new Error("ABI compatibility self-test failed");
if (!baseline) {
    console.log("Compatibility comparison self-test passed. Supply a published contracts directory to compare.");
} else {
    const issues = [];
    if (!fs.existsSync(path.join(baseline, "common.json"))) issues.push("common.json missing from baseline");
    const oldAbi = path.join(baseline, "abi-v1.json");
    if (!fs.existsSync(oldAbi)) issues.push("C ABI baseline missing");
    else if (JSON.stringify(read(oldAbi)) !== JSON.stringify(currentAbi)) issues.push("C ABI declarations changed");
    for (const name of fs.readdirSync(baseline).filter(n => n.endsWith(".json") && !["index.json", "abi-v1.json"].includes(n))) {
        const target = path.join(current, name);
        if (!fs.existsSync(target)) issues.push(name + " removed");
        else {
            const previous = read(path.join(baseline, name)), next = read(target);
            issues.push(...(name === "common.json" ? differences(previous, next, name)
                : backendDifferences(previous, next, name)));
        }
    }
    const oldIndex = path.join(baseline, "index.json");
    if (!fs.existsSync(oldIndex)) issues.push("index.json missing from baseline");
    else {
        const routes = new Map(read(path.join(current, "index.json")).routes.map(r => [r.backend + "/" + r.operation, r]));
        for (const route of read(oldIndex).routes) {
            const key = route.backend + "/" + route.operation;
            if (!fs.existsSync(path.join(baseline, route.backend + ".json")))
                issues.push(route.backend + ".json missing from baseline");
            const target = routes.get(key);
            if (!target) { issues.push(key + " removed"); continue; }
            for (const action of route.actions || [])
                if (!(target.actions || []).includes(action)) issues.push(key + "/" + action + " removed");
            if (route.response !== target.response) issues.push(key + " response form changed");
            if (route.effects !== target.effects) issues.push(key + " effects changed");
            if (route.retry_advice && route.retry_advice !== target.retry_advice) issues.push(key + " retry advice changed");
            if (route.callback && route.callback !== target.callback) issues.push(key + " callback contract changed");
            for (const [action, effect] of Object.entries(route.action_effects || {}))
                if (target.action_effects?.[action] !== effect) issues.push(key + "/" + action + " effects changed");
            for (const [action, advice] of Object.entries(route.action_retry_advice || {}))
                if (target.action_retry_advice?.[action] !== advice) issues.push(key + "/" + action + " retry advice changed");
            for (const [action, form] of Object.entries(route.action_response_forms || {}))
                if (target.action_response_forms?.[action] !== form) issues.push(key + "/" + action + " response form changed");
            for (const [action, schema] of Object.entries(route.action_response_schemas || {})) {
                const next = target.action_response_schemas?.[action];
                if (!next) issues.push(key + "/" + action + " response schema removed");
                else issues.push(...responseDifferences(schema, next, key + "/" + action + "/response"));
            }
            for (const [endpoint, schema] of Object.entries(route.path_response_schemas || {})) {
                const next = target.path_response_schemas?.[endpoint];
                if (!next) issues.push(key + "/" + endpoint + " response schema removed");
                else issues.push(...responseDifferences(schema, next, key + "/" + endpoint + "/response"));
            }
            if (route.response_schema && !target.response_schema) issues.push(key + " response schema removed");
            else if (route.response_schema) issues.push(...responseDifferences(route.response_schema, target.response_schema, key + "/response"));
        }
    }
    if (issues.length) { console.error(issues.join("\n")); process.exitCode = 1; }
    else console.log("No structural contract changes detected.");
}
