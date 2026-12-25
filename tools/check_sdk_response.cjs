const { checkResult, load, valid } = require("../library/validate.cjs");
const fs = require("node:fs");
const [backend, operation, action] = process.argv.slice(2);
try {
    const value = JSON.parse(fs.readFileSync(0, "utf8"));
    if (backend === "--diagnose") {
        const { request, response } = value;
        const route = load("index.json").routes.find(r => r.backend === request.backend && r.operation === request.operation);
        const rule = route?.path_response_schemas?.[request.parameters?.http_path]
            || route?.action_response_schemas?.[request.action] || route?.response_schema;
        const failures = [];
        function inspect(item, schema, location) {
            if (!schema || valid(item, schema, schema)) return;
            if (schema.properties && item && typeof item === "object" && !Array.isArray(item)) {
                for (const key of schema.required || [])
                    if (!Object.hasOwn(item, key)) failures.push(location + "/" + key + " missing");
                for (const [key, sub] of Object.entries(schema.properties))
                    if (Object.hasOwn(item, key)) inspect(item[key], sub, location + "/" + key);
            } else if (schema.items && Array.isArray(item)) {
                item.forEach(entry => inspect(entry, schema.items, location + "/*"));
            } else failures.push(location + " invalid");
        }
        if (rule) inspect(response, rule, "$");
        console.log(JSON.stringify([...new Set(failures.length ? failures : ["contract mismatch or unavailable"])]));
        process.exit(0);
    }
    const result = backend === "--result" ? checkResult(value.request, value.response)
        : checkResult({ backend, operation, ...(action ? { action } : {}) }, value);
    process.exit(result === null ? 2 : result ? 0 : 1);
} catch { process.exit(1); }
