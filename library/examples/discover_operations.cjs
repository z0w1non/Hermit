'use strict';

// Inspect the installed SDK contracts without contacting a backend.
const fs = require('node:fs');
const path = require('node:path');
const contracts = path.resolve(__dirname, '..', 'contracts');
const read = name => JSON.parse(fs.readFileSync(path.join(contracts, name), 'utf8'));

function discover(backend, operation, action, includeSchemas = false) {
    const index = read('index.json');
    const backends = [...new Set(index.routes.map(route => route.backend))].sort();
    if (backend === undefined) return { backends };
    if (!backends.includes(backend)) return null;
    const routes = index.routes.filter(route => route.backend === backend);
    if (operation === undefined) return {
        backend, operations: routes.map(route => route.operation).sort()
    };
    const route = routes.find(item => item.operation === operation);
    if (!route) return null;
    if (action !== undefined && !route.actions.includes(action)) return null;
    const schemaFile = backend + '.json';
    const schema = read(schemaFile);
    const requestSchema = schema.oneOf.find(item =>
        item.properties?.backend?.const === backend && item.properties?.operation?.const === operation);
    if (!requestSchema) throw new Error('Missing request schema');
    const common = read('common.json');
    const result = {
        backend, operation,
        actions: route.actions,
        description: route.description,
        response: route.response,
        action_response_forms: route.action_response_forms,
        effects: route.effects,
        action_effects: route.action_effects,
        retry_advice: route.retry_advice,
        action_retry_advice: route.action_retry_advice,
        callback: route.callback,
        example_lines: route.example_lines,
        schema_file: schemaFile,
        common_required: common.$defs.request.required,
        request_schema: requestSchema
    };
    if (includeSchemas) {
        result.response_schema = route.response_schema;
        result.path_request_schemas = route.path_request_schemas;
        result.path_response_schemas = route.path_response_schemas;
        result.path_method_effects = route.path_method_effects;
    }
    if (action !== undefined) {
        result.selected_action = {
            action,
            response: route.action_response_forms?.[action] ?? route.response,
            effects: route.action_effects?.[action] ?? route.effects,
            retry_advice: route.action_retry_advice?.[action] ?? route.retry_advice
        };
        if (includeSchemas)
            result.selected_action.response_schema = route.action_response_schemas?.[action] ?? route.response_schema;
    }
    return result;
}

if (require.main === module) {
    const args = process.argv.slice(2);
    const includeSchemas = args.at(-1) === '--schemas';
    if (includeSchemas) args.pop();
    if (args.length > 3) {
        process.exitCode = 2;
    } else {
        try {
            const result = discover(args[0], args[1], args[2], includeSchemas);
            if (result === null) process.exitCode = 1;
            // Keep native-shell JSON pipelines independent of the active code page.
            else process.stdout.write(JSON.stringify(result).replace(/[\u0080-\uffff]/g,
                char => '\\u' + char.charCodeAt(0).toString(16).padStart(4, '0')) + '\n');
        } catch {
            process.exitCode = 2;
        }
    }
}

module.exports = { discover };
