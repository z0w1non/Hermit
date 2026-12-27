// Emit structural schema test cases for an independent JSON Schema validator.
const fs = require("node:fs");
const path = require("node:path");
const { load, valid } = require("../library/validate.cjs");
const { execFileSync } = require("node:child_process");
// JSON Schema compares compound values structurally and permits boolean schemas.
for (const [schema, value] of [
    [{ const: { a: 1, b: [2] } }, { b: [2], a: 1 }],
    [{ enum: [[1, 2], { x: true }] }, [2, 1]],
    [{ enum: [[1, 2], { x: true }] }, { x: true }],
    [{ propertyNames: false }, { key: 1 }],
    [{ propertyNames: false }, {}],
    [{ not: false }, 1],
    [{ items: false, prefixItems: [{ type: "integer" }] }, [1]],
    [{ items: false, prefixItems: [{ type: "integer" }] }, [1, 2]]
]) process.stdout.write(JSON.stringify({ response_schema: schema, value, valid: valid(value, schema, schema) }) + "\n");
const responses = execFileSync(process.execPath, [path.join(__dirname, "check_sdk_contracts.cjs"), "--schema-cases"],
    { encoding: "utf8", maxBuffer: 16 * 1024 * 1024 });
process.stdout.write(responses);
const examples = fs.readFileSync(path.join(__dirname, "../library/examples/requests.jsonl"), "utf8")
    .trim().split(/\r?\n/).map(line => JSON.parse(line));
for (const request of examples) {
    const name = request.backend + ".json";
    const schema = load(name);
    const emit = value => process.stdout.write(JSON.stringify({ schema: name, value, valid: valid(value, schema, schema) }) + "\n");
    emit(request);
    for (const key of Object.keys(request)) {
        const missing = { ...request };
        delete missing[key];
        emit(missing);
        for (const replacement of [null, false, 0, "", [], {}]) emit({ ...request, [key]: replacement });
    }
    // Exercise nested schemas with the same examples, including array items.
    const visit = (value, trail, depth) => {
        if (!value || typeof value !== "object" || depth > 3) return;
        for (const key of Object.keys(value).slice(0, 8)) {
            const next = [...trail, key];
            for (const replacement of [null, false, 0, "", [], {}]) {
                const copy = structuredClone(request);
                let parent = copy;
                for (const segment of next.slice(0, -1)) parent = parent[segment];
                parent[key] = replacement;
                emit(copy);
            }
            visit(value[key], next, depth + 1);
        }
    };
    visit(request, [], 0);
}

// Exercise each subschema independently, including constraints that no
// published example happens to reach. References retain their source document.
const names = fs.readdirSync(path.join(__dirname, "../library/contracts"))
    .filter(name => name.endsWith(".json") && !["index.json", "abi-v1.json"].includes(name));
const escapePointer = key => String(key).replace(/~/g, "~0").replace(/\//g, "~1");
function visitDocument(name, document, rootRule = document, rootPointer = "") {
    function visitRule(rule, pointer) {
        if (typeof rule !== "boolean" && (!rule || typeof rule !== "object" || Array.isArray(rule))) return;
        const values = [null, false, true, 0, 1, -1, 0.5, "", "a", "😀", [], [null], {}, { unexpected: 1 }];
        if (typeof rule === "object") {
            if (Object.hasOwn(rule, "const")) values.push(rule.const);
            if (rule.enum) values.push(...rule.enum);
            for (const key of ["minimum", "maximum"])
                if (typeof rule[key] === "number") values.push(rule[key] - 1, rule[key], rule[key] + 1);
            for (const key of ["minLength", "maxLength"]) {
                if (!Number.isInteger(rule[key]) || rule[key] > 4096) continue;
                for (const n of [rule[key] - 1, rule[key], rule[key] + 1])
                    if (n >= 0) values.push("a".repeat(n), "😀".repeat(n));
            }
            for (const key of ["minItems", "maxItems"]) {
                if (!Number.isInteger(rule[key]) || rule[key] > 1000) continue;
                for (const n of [rule[key] - 1, rule[key], rule[key] + 1])
                    if (n >= 0) values.push(Array(n).fill(null));
            }
        }
        for (const value of values)
            process.stdout.write(JSON.stringify({ schema: name, pointer, value, valid: valid(value, rule, document) }) + "\n");
        if (typeof rule !== "object") return;
        for (const key of ["properties", "$defs"])
            for (const [child, sub] of Object.entries(rule[key] || {}))
                visitRule(sub, pointer + "/" + key + "/" + escapePointer(child));
        for (const key of ["items", "additionalProperties", "propertyNames", "not", "if", "then", "else"])
            if (Object.hasOwn(rule, key)) visitRule(rule[key], pointer + "/" + key);
        for (const key of ["allOf", "anyOf", "oneOf", "prefixItems"])
            for (const [index, sub] of (rule[key] || []).entries())
                visitRule(sub, pointer + "/" + key + "/" + index);
    }
    visitRule(rootRule, rootPointer);
}
for (const name of names) visitDocument(name, load(name));
const index = JSON.parse(fs.readFileSync(path.join(__dirname, "../library/contracts/index.json"), "utf8"));
for (const [i, route] of index.routes.entries()) {
    const prefix = "/routes/" + i;
    if (route.response_schema) visitDocument("index.json", index, route.response_schema, prefix + "/response_schema");
    for (const field of ["action_response_schemas", "path_response_schemas"])
        for (const [key, rule] of Object.entries(route[field] || {}))
            visitDocument("index.json", index, rule, prefix + "/" + field + "/" + escapePointer(key));
}
