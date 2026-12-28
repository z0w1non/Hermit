const { load, valid } = require("../library/validate.cjs");
const index = load("index.json");
const files = ["common", ...new Set(index.routes.map(route => route.backend))];
// Only visit schema positions. Property names may themselves be schema keywords.
const scalar = new Set(["$schema", "$ref", "description", "title", "type", "const", "enum", "required",
    "minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum", "minLength", "maxLength", "pattern", "contentEncoding", "minItems",
    "maxItems", "minProperties", "maxProperties"]);
const maps = new Set(["$defs", "properties"]);
const lists = new Set(["allOf", "anyOf", "oneOf", "prefixItems"]);
const singles = new Set(["not", "if", "then", "else", "items", "additionalProperties", "propertyNames"]);
let count = 0;
function inspect(rule, document, location) {
    ++count;
    if (typeof rule === "boolean") return;
    if (!rule || typeof rule !== "object" || Array.isArray(rule)) throw new Error(location + " invalid schema");
    for (const [key, value] of Object.entries(rule)) {
        const at = location + "/" + key;
        if (maps.has(key)) {
            for (const [name, child] of Object.entries(value)) inspect(child, document, at + "/" + name);
        } else if (lists.has(key)) {
            for (const [index, child] of value.entries()) inspect(child, document, at + "/" + index);
        } else if (singles.has(key)) inspect(value, document, at);
        else if (!scalar.has(key)) throw new Error(at + " unsupported schema keyword");
        else if (key === "pattern") new RegExp(value);
        else if (key === "$ref") {
            const [file, fragment] = value.split("#");
            const target = file ? load(file) : document;
            const resolved = (fragment || "").split("/").slice(1)
                .reduce((v, k) => v?.[k.replace(/~1/g, "/").replace(/~0/g, "~")], target);
            if (resolved === undefined) throw new Error(at + " unresolved reference " + value);
        } else if (key === "type" && !(Array.isArray(value) ? value : [value])
            .every(type => ["object", "array", "string", "number", "integer", "boolean", "null"].includes(type)))
            throw new Error(at + " unsupported type");
        else if (key === "contentEncoding" && value !== "base64") throw new Error(at + " unsupported encoding");
    }
}
for (const file of files) {
    const document = load(file + ".json");
    inspect(document, document, file);
}
// The distribution check must also reject unsupported nested constraints.
for (const schema of [{ uniqueItems: true }, { properties: { value: { multipleOf: 2 } } },
    { anyOf: [{ contains: { type: "string" } }] }, { contentEncoding: "base32" }]) {
    let rejected = false;
    try { inspect(schema, schema, "test"); } catch { rejected = true; }
    if (!rejected) throw new Error("Unsupported schema keyword accepted");
}
// The public port is a decimal string. Check the whole numeric domain and
// trailing line terminators, which JavaScript's $ can otherwise accept.
const portRule = load("common.json").$defs.request.properties.port;
for (let port = 0; port <= 65536; ++port) {
    for (const value of [String(port), String(port).padStart(5, "0")])
        if (valid(value, portRule, {}) !== (port >= 1 && port <= 65535))
            throw new Error("Port range schema mismatch at " + port);
}
for (const value of ["", "000001", "80\n", "80\r", "80\u2028", "+80", " 80", "80 "])
    if (valid(value, portRule, {})) throw new Error("Invalid port schema accepted");
const requestFields = load("common.json").$defs.request.properties;
for (const name of ["connect_timeout", "request_timeout"]) {
    for (const value of [1, 2147483])
        if (!valid(value, requestFields[name], {})) throw new Error(name + " rejected boundary");
    for (const value of [-1, 0, 2147484, 0.5, "1", null])
        if (valid(value, requestFields[name], {})) throw new Error(name + " accepted invalid boundary");
}
for (const route of index.routes) {
    const schemas = [route.response_schema, ...Object.values(route.action_response_schemas || {}),
        ...Object.values(route.path_response_schemas || {}), ...Object.values(route.path_request_schemas || {})].filter(Boolean);
    for (const [i, schema] of schemas.entries())
        inspect(schema, schema, route.backend + "/" + route.operation + "/response/" + i);
    if (route.response === "operation_specific") {
        for (const action of route.actions) {
            if (!route.action_response_schemas?.[action] && !route.action_response_forms?.[action])
                throw new Error(route.backend + "/" + route.operation + "/" + action + " missing response contract");
        }
    }
}
if (valid(0, { minimum: 1 }, {}) || valid(0, { exclusiveMinimum: 0 }, {})
    || valid(1, { exclusiveMaximum: 1 }, {}) || !valid(0.5, { exclusiveMinimum: 0, exclusiveMaximum: 1 }, {})
    || valid("x", { minLength: 2 }, {}) ||
    valid([1], { items: false }, {}) || valid({ x: 1 }, { additionalProperties: false }, {}))
    throw new Error("Schema keyword behavior failed");
const refDocument = { $defs: { positive: { type: "integer", minimum: 1 } } };
if (!valid(2, { $ref: "#/$defs/positive", maximum: 2 }, refDocument) ||
    valid(3, { $ref: "#/$defs/positive", maximum: 2 }, refDocument) ||
    valid(0, { $ref: "#/$defs/positive", maximum: 2 }, refDocument))
    throw new Error("Schema reference sibling constraints failed");
const booleanDocument = { $defs: { "a/b~c": false } };
if (valid({ key: 1 }, { propertyNames: false }, {}) || !valid({}, { propertyNames: false }, {})
    || !valid({ b: [2], a: 1 }, { const: { a: 1, b: [2] } }, {})
    || !valid([1, 2], { enum: [[1, 2]] }, {}) || valid([2, 1], { enum: [[1, 2]] }, {}))
    throw new Error("JSON value equality or boolean propertyNames validation failed");
if (valid(1, { $ref: "#/$defs/a~1b~0c" }, booleanDocument)
    || valid(1, { if: false, else: false }, {}) || valid(1, { if: true, then: false }, {})
    || !valid(1, { if: false, then: false }, {}))
    throw new Error("Boolean schema or JSON pointer validation failed");
console.log("Verified supported keywords and references in " + count + " schema nodes.");
