const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const read = file => JSON.parse(fs.readFileSync(file, "utf8"));
const current = path.join(root, "library/contracts");
// JSON Schema integer values are also numbers. Type arrays denote unions.
function typeSubset(subset, superset) {
    const left = Array.isArray(subset) ? subset : [subset];
    const right = Array.isArray(superset) ? superset : [superset];
    return left.every(type => right.includes(type) || (type === "integer" && right.includes("number")));
}
const numericBounds = ["minimum", "exclusiveMinimum", "maximum", "exclusiveMaximum"];
// Return whether the candidate's numeric interval excludes a previously valid
// endpoint. Open and closed endpoints can use different schema keywords.
function narrowedNumericBounds(previous, next) {
    const issues = [];
    for (const [closed, open, lower] of [["minimum", "exclusiveMinimum", true], ["maximum", "exclusiveMaximum", false]]) {
        const endpoint = rule => {
            const candidates = [closed, open].filter(key => typeof rule[key] === "number")
                .map(key => ({ value: rule[key], open: key === open, key }));
            return candidates.sort((a, b) => a.value === b.value ? Number(b.open) - Number(a.open)
                : lower ? b.value - a.value : a.value - b.value)[0];
        };
        const before = endpoint(previous), after = endpoint(next);
        if (after && (!before || (lower ? after.value > before.value : after.value < before.value)
            || after.value === before.value && after.open && !before.open)) issues.push(after.key);
    }
    return issues;
}
// Instance values have ordered arrays even when an object key is named like
// a schema keyword, such as "required" or "anyOf".
function jsonIdentity(value) {
    if (Array.isArray(value)) return "[" + value.map(jsonIdentity).join(",") + "]";
    if (value && typeof value === "object")
        return "{" + Object.keys(value).sort().map(key => JSON.stringify(key) + ":" + jsonIdentity(value[key])).join(",") + "}";
    return JSON.stringify(value);
}
// Schema object member order does not affect validation.
function schemaIdentity(value, keyword = "") {
    if (["const", "default"].includes(keyword)) return jsonIdentity(value);
    if (Array.isArray(value)) {
        const members = value.map(item => keyword === "enum" ? jsonIdentity(item) : schemaIdentity(item));
        if (["anyOf", "oneOf", "allOf", "required", "enum", "type"].includes(keyword)) members.sort();
        return "[" + members.join(",") + "]";
    }
    if (value && typeof value === "object") {
        if (["properties", "$defs"].includes(keyword))
            return "{" + Object.keys(value).sort().map(key => JSON.stringify(key) + ":" + schemaIdentity(value[key])).join(",") + "}";
        return "{" + Object.keys(value).sort().map(key => JSON.stringify(key) + ":" +
            schemaIdentity(value[key], key)).join(",") + "}";
    }
    return JSON.stringify(value);
}
function matchAlternatives(previous, next) {
    const remaining = [...next];
    const unmatched = [];
    for (const rule of previous) {
        const index = remaining.findIndex(candidate => schemaIdentity(candidate) === schemaIdentity(rule));
        if (index < 0) unmatched.push(rule);
        else remaining.splice(index, 1);
    }
    return { unmatched, remaining };
}
function containsJson(values, value) {
    const identity = jsonIdentity(value);
    return values.some(candidate => jsonIdentity(candidate) === identity);
}
// Compare a published contracts directory with the current release candidate.
function differences(previous, next, location = "$", closedProperties = false, propertyMap = false, additionalRule) {
    const issues = [];
    if (!previous || !next || typeof previous !== "object" || typeof next !== "object") {
        if (JSON.stringify(previous) !== JSON.stringify(next)) issues.push(location + " changed");
        return issues;
    }
    if (Array.isArray(previous)) {
        if (!Array.isArray(next)) return [location + " alternatives changed"];
        if (location.endsWith("/anyOf") || location.endsWith("/oneOf")) {
            const { unmatched, remaining } = matchAlternatives(previous, next);
            // Adding an anyOf alternative broadens accepted input. A oneOf
            // addition can invalidate values through overlap.
            if (!unmatched.length && (!remaining.length || location.endsWith("/anyOf"))) return issues;
        }
        // allOf is an unordered conjunction. Match conditional branches by
        // their discriminator so inserting an action does not shift every rule.
        if (location.endsWith("/allOf")) {
            const identity = rule => schemaIdentity(rule?.if || rule);
            const remaining = [...next];
            for (const rule of previous) {
                const index = remaining.findIndex(candidate => identity(candidate) === identity(rule));
                if (index < 0) issues.push(location + " constraint changed");
                else issues.push(...differences(rule, remaining.splice(index, 1)[0], location + "/constraint"));
            }
            if (remaining.length) issues.push(location + " constraint added");
            return issues;
        }
        if (previous.length !== next.length) issues.push(location + " alternatives changed");
        for (let i = 0; i < Math.min(previous.length, next.length); ++i)
            issues.push(...differences(previous[i], next[i], location + "/" + i));
        return issues;
    }
    // Property names are instance field names, even when they coincide with
    // schema keywords such as "minimum", "type", or "required".
    if (propertyMap) {
        for (const key of Object.keys(previous)) {
            if (!Object.hasOwn(next, key)) issues.push(location + "/" + key + " removed");
            else issues.push(...differences(previous[key], next[key], location + "/" + key));
        }
        if (propertyMap === "properties" && !closedProperties) for (const [key, rule] of Object.entries(next)) {
            if (Object.hasOwn(previous, key)) continue;
            if (additionalRule && typeof additionalRule === "object")
                issues.push(...differences(additionalRule, rule, location + "/" + key));
            else if (rule !== true && JSON.stringify(rule) !== "{}")
                issues.push(location + "/" + key + " added constraint");
        }
        return issues;
    }
    for (const key of narrowedNumericBounds(previous, next)) issues.push(location + "/" + key + " narrowed");
    for (const key of Object.keys(previous)) {
        if (numericBounds.includes(key)) continue;
        if (["description", "title", "examples", "$comment"].includes(key)) continue;
        if (key === "const" && key in next) {
            if (jsonIdentity(previous[key]) !== jsonIdentity(next[key])) issues.push(location + "/const changed");
            continue;
        }
        // Negation and conditional predicates reverse or change the meaning
        // of a local refinement. Require an equivalent predicate.
        if (["not", "if"].includes(key) && key in next) {
            if (schemaIdentity(previous[key]) !== schemaIdentity(next[key]))
                issues.push(location + "/" + key + " changed");
            continue;
        }
        if (!(key in next) && ["minimum", "maximum", "minLength", "maxLength", "minItems", "maxItems",
            "minProperties", "maxProperties", "pattern", "contentEncoding", "not", "if", "then", "else"].includes(key)) continue;
        if (key === "additionalProperties" && previous[key] === false && next[key] !== false) continue;
        if (key === "type" && key in next && typeSubset(previous[key], next[key])) continue;
        if (!(key in next)) issues.push(location + "/" + key + " removed");
        else if (["required", "enum"].includes(key) && Array.isArray(previous[key]) && Array.isArray(next[key])) {
            const removed = previous[key].filter(v => !containsJson(next[key], v));
            const added = next[key].filter(v => !containsJson(previous[key], v));
            if ((key === "enum" && removed.length) || (key === "required" && added.length))
                issues.push(location + "/" + key + " narrowed");
        } else if (!["minimum", "maximum", "minLength", "maxLength", "minItems", "maxItems", "minProperties", "maxProperties"].includes(key))
            issues.push(...differences(previous[key], next[key], location + "/" + key,
                key === "properties" && previous.additionalProperties === false,
                ["properties", "$defs"].includes(key) ? key : false,
                key === "properties" ? previous.additionalProperties : undefined));
    }
    for (const key of Object.keys(next)) {
        if (numericBounds.includes(key)) continue;
        if (["description", "title", "examples", "$comment"].includes(key)) continue;
        if (key === "properties" && !(key in previous) && previous.additionalProperties !== false) {
            for (const [name, rule] of Object.entries(next.properties)) {
                if (previous.additionalProperties && typeof previous.additionalProperties === "object")
                    issues.push(...differences(previous.additionalProperties, rule, location + "/properties/" + name));
                else if (rule !== true && JSON.stringify(rule) !== "{}")
                    issues.push(location + "/properties/" + name + " added constraint");
            }
        }
        if (!(key in previous) && ["required", "minimum", "maximum", "minLength", "maxLength", "minItems", "maxItems",
            "minProperties", "maxProperties", "pattern", "contentEncoding", "const", "enum", "not", "if", "then", "else", "additionalProperties",
            "allOf", "anyOf", "oneOf", "items", "prefixItems", "propertyNames", "$ref", "exclusiveMinimum", "exclusiveMaximum", "multipleOf", "uniqueItems"].includes(key))
            issues.push(location + "/" + key + " added");
    }
    for (const key of ["minLength", "minItems", "minProperties"])
        if (typeof previous[key] === "number" && typeof next[key] === "number" && next[key] > previous[key])
            issues.push(location + "/" + key + " narrowed");
    for (const key of ["maxLength", "maxItems", "maxProperties"])
        if (typeof previous[key] === "number" && typeof next[key] === "number" && next[key] < previous[key])
            issues.push(location + "/" + key + " narrowed");
    for (const key of ["type", "const", "default"])
        if (!(key in previous) && key in next) issues.push(location + "/" + key + " added");
    return issues;
}
// Consumers rely on response fields remaining present and on the documented
// set of possible values. Check output widening as well as input narrowing.
function responseDifferences(previous, next, location = "$") {
    const issues = [];
    function inspect(a, b, at, propertyMap = false) {
        if (!a || !b || typeof a !== "object" || typeof b !== "object") {
            if (JSON.stringify(a) !== JSON.stringify(b)) issues.push(at + " changed");
            return;
        }
        if (Array.isArray(a)) {
            if (at.endsWith("/allOf")) {
                if (!Array.isArray(b)) { issues.push(at + " changed"); return; }
                // Conjunction order is immaterial. Match unchanged branches first,
                // then compare conditional branches by their predicate.
                const remaining = [...b];
                const unmatched = [];
                for (const branch of a) {
                    const index = remaining.findIndex(candidate => schemaIdentity(candidate) === schemaIdentity(branch));
                    if (index < 0) unmatched.push(branch);
                    else remaining.splice(index, 1);
                }
                for (const branch of unmatched) {
                    const index = branch && typeof branch === "object" && Object.hasOwn(branch, "if")
                        ? remaining.findIndex(candidate => candidate && typeof candidate === "object"
                            && Object.hasOwn(candidate, "if") && schemaIdentity(candidate.if) === schemaIdentity(branch.if))
                        : -1;
                    if (index < 0) issues.push(at + " constraint removed or changed");
                    else inspect(branch, remaining.splice(index, 1)[0], at + "/constraint");
                }
                // Additional conjuncts can only narrow the response set.
                return;
            }
            if (at.endsWith("/anyOf") || at.endsWith("/oneOf")) {
                const { unmatched, remaining } = matchAlternatives(a, Array.isArray(b) ? b : []);
                // Removing an anyOf alternative narrows possible responses.
                if (Array.isArray(b) && !remaining.length && (!unmatched.length || at.endsWith("/anyOf"))) return;
            }
            if (!Array.isArray(b) || a.length !== b.length) issues.push(at + " alternatives changed");
            if (Array.isArray(b)) a.forEach((value, i) => inspect(value, b[i], at + "/" + i));
            return;
        }
        if (propertyMap) {
            for (const key of Object.keys(a)) {
                if (!Object.hasOwn(b, key)) issues.push(at + "/" + key + " removed");
                else inspect(a[key], b[key], at + "/" + key);
            }
            return;
        }
        if (Array.isArray(a.required) && (!Array.isArray(b.required)
            || a.required.some(key => !b.required.includes(key)))) issues.push(at + "/required weakened");
        if (Array.isArray(a.enum) && (!Array.isArray(b.enum)
            || b.enum.some(value => !containsJson(a.enum, value)))) issues.push(at + "/enum widened");
        for (const key of narrowedNumericBounds(b, a)) issues.push(at + "/" + key + " weakened");
        for (const key of ["minLength", "minItems", "minProperties"])
            if (typeof a[key] === "number" && (b[key] === undefined || b[key] < a[key]))
                issues.push(at + "/" + key + " weakened");
        for (const key of ["maxLength", "maxItems", "maxProperties"])
            if (typeof a[key] === "number" && (b[key] === undefined || b[key] > a[key]))
                issues.push(at + "/" + key + " weakened");
        if (a.additionalProperties === false && b.additionalProperties !== false)
            issues.push(at + "/additionalProperties widened");
        if (a.additionalProperties === false && a.properties && b.properties
            && Object.keys(b.properties).some(key => !Object.hasOwn(a.properties, key)))
            issues.push(at + "/properties widened");
        // A newly named response field was previously governed by the
        // additional-properties schema, including when no properties existed.
        if (a.additionalProperties && typeof a.additionalProperties === "object" && b.properties)
            for (const [key, rule] of Object.entries(b.properties))
                if (!Object.hasOwn(a.properties || {}, key)) inspect(a.additionalProperties, rule, at + "/properties/" + key);
        const directional = ["required", "enum", ...numericBounds, "minLength", "minItems", "minProperties",
            "maxLength", "maxItems", "maxProperties"];
        for (const key of Object.keys(a)) {
            if (directional.includes(key) || ["description", "title"].includes(key)) continue;
            if (key === "const" && key in b) {
                if (jsonIdentity(a[key]) !== jsonIdentity(b[key])) issues.push(at + "/const changed");
                continue;
            }
            if (["not", "if"].includes(key) && key in b) {
                if (schemaIdentity(a[key]) !== schemaIdentity(b[key])) issues.push(at + "/" + key + " changed");
                continue;
            }
            if (key === "type" && key in b && typeSubset(b[key], a[key])) continue;
            if (!(key in b)) issues.push(at + "/" + key + " removed");
            else inspect(a[key], b[key], at + "/" + key, ["properties", "$defs"].includes(key) ? key : false);
        }
        for (const key of Object.keys(b)) {
            if (key in a || directional.includes(key) || ["description", "title"].includes(key)) continue;
            if (key === "properties" && a.additionalProperties && typeof a.additionalProperties === "object") continue;
            issues.push(at + "/" + key + " added");
        }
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
// The shared result describes output. Its compatibility direction is the
// reverse of the request definitions in the same schema document.
function commonDifferences(previous, next, location) {
    const oldResult = previous.$defs?.result;
    const newResult = next.$defs?.result;
    const withoutResult = document => {
        const copy = structuredClone(document);
        if (copy.$defs) delete copy.$defs.result;
        return copy;
    };
    const issues = differences(withoutResult(previous), withoutResult(next), location);
    if (oldResult && !newResult) issues.push(location + "/result removed");
    else if (oldResult) issues.push(...responseDifferences(oldResult, newResult, location + "/result/response"));
    else if (newResult) issues.push(location + "/result added");
    return issues;
}
const a = { type: "object", required: ["a"], properties: { a: { type: "string", enum: ["x", "y"] } } };
if (!differences(a, { ...a, allOf: [{ required: ["b"] }] }).some(issue => issue.includes("allOf added")))
    throw new Error("Added applicator input compatibility self-test failed");
const b = { type: "object", required: ["a", "b"], properties: { a: { type: "string", enum: ["x"] } } };
if (differences(a, b).length !== 2 || differences(a, a).length) throw new Error("Compatibility self-test failed");
const open = { type: "object", properties: {} };
const typed = { type: "object", properties: { value: { type: "string" } } };
const dictionary = { type: "object", additionalProperties: { type: "number" } };
if (!differences(dictionary, { ...dictionary, properties: { value: { type: "integer" } } }).length ||
    differences(dictionary, { ...dictionary, properties: { value: { type: "number" } } }).length ||
    !responseDifferences(dictionary, { ...dictionary, properties: { value: { type: "string" } } }).length ||
    responseDifferences(dictionary, { ...dictionary, properties: { value: { type: "integer" } } }).length)
    throw new Error("Dictionary compatibility self-test failed");
if (!differences(open, typed).length || differences({ ...open, additionalProperties: false },
    { ...typed, additionalProperties: false }).length)
    throw new Error("Open object input compatibility self-test failed");
if (!differences({ type: "object" }, typed).length ||
    differences({ type: "object", additionalProperties: false }, { ...typed, additionalProperties: false }).length)
    throw new Error("Implicit open object input compatibility self-test failed");
if (differences({ type: "integer" }, { type: "number" }).length ||
    !differences({ type: "number" }, { type: "integer" }).length ||
    differences({ type: ["string", "null"] }, { type: ["null", "string", "number"] }).length ||
    responseDifferences({ type: "number" }, { type: "integer" }).length ||
    !responseDifferences({ type: "integer" }, { type: "number" }).length)
    throw new Error("Type inclusion compatibility self-test failed");
if (!differences({ minimum: 1 }, { minimum: 2 }).length ||
    !differences({ maximum: 5 }, { maximum: 4 }).length ||
    !differences({ type: "array" }, { type: "array", minItems: 1 }).length ||
    !differences({ maxItems: 5 }, { maxItems: 4 }).length ||
    !differences({ type: "string" }, { type: "integer" }).length)
    throw new Error("Compatibility boundary self-test failed");
if (!differences({ anyOf: [{ type: "string" }] }, { anyOf: {} }).length)
    throw new Error("Compatibility alternative self-test failed");
const alternatives = [{ type: "string" }, { type: "integer" }];
const conjunctions = [{ if: { const: "a" }, then: { type: "string" } },
    { if: { const: "b" }, then: { type: "integer" } }];
if (responseDifferences({ allOf: conjunctions }, { allOf: [...conjunctions].reverse() }).length
    || responseDifferences({ allOf: conjunctions }, { allOf: [...conjunctions, { maximum: 4 }] }).length
    || !responseDifferences({ allOf: conjunctions }, { allOf: [conjunctions[0]] }).length
    || !responseDifferences({ allOf: conjunctions }, { allOf: [conjunctions[0],
        { if: { const: "b" }, then: { type: "number" } }] }).length)
    throw new Error("Response conjunction compatibility self-test failed");
if (differences({ anyOf: alternatives }, { anyOf: [...alternatives].reverse() }).length ||
    responseDifferences({ oneOf: alternatives }, { oneOf: [...alternatives].reverse() }).length ||
    differences({ anyOf: alternatives }, { anyOf: [...alternatives, { type: "null" }] }).length ||
    responseDifferences({ anyOf: alternatives }, { anyOf: [alternatives[0]] }).length ||
    !differences({ oneOf: alternatives }, { oneOf: [...alternatives, { type: "number" }] }).length ||
    !responseDifferences({ anyOf: alternatives }, { anyOf: [...alternatives, { type: "null" }] }).length)
    throw new Error("Alternative compatibility direction self-test failed");
if (!differences({ not: { enum: ["a"] } }, { not: { enum: ["a", "b"] } }).length ||
    !differences({ if: { const: "a" }, then: { type: "string" } },
        { if: { const: "b" }, then: { type: "string" } }).length ||
    responseDifferences({ not: { anyOf: alternatives } }, { not: { anyOf: [...alternatives].reverse() } }).length)
    throw new Error("Predicate compatibility self-test failed");
if (!differences({ type: "string" }, { type: "string", contentEncoding: "base64" }).length)
    throw new Error("Compatibility encoding self-test failed");
if (!differences({ type: "integer" }, { type: "integer", default: 1 }).length
    || !differences({ type: "integer", default: 1 }, { type: "integer", default: 2 }).length
    || !differences({ type: "integer", default: 1 }, { type: "integer" }).length)
    throw new Error("Default annotation compatibility self-test failed");
if (!differences({ if: { const: "a" }, then: { type: "string" } },
    { if: { const: "a" }, then: { type: "string" }, else: { type: "integer" } }).length ||
    !differences({ if: { const: "a" } }, { if: { const: "a" }, then: { type: "string" } }).length ||
    differences({ if: { const: "a" }, else: { type: "integer" } }, { if: { const: "a" } }).length)
    throw new Error("Conditional branch input compatibility self-test failed");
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
for (const [oldRule, newRule] of [
    [{ required: ["id"] }, { required: ["id", "status"] }],
    [{ enum: ["ok", "error"] }, { enum: ["ok"] }],
    [{ type: "integer", minimum: 0 }, { type: "integer", minimum: 1 }],
    [{ type: "array", maxItems: 5 }, { type: "array", maxItems: 3 }],
    [{ properties: { id: { type: "string" } } }, { properties: { id: { type: "string" }, status: { type: "string" } } }]
]) if (responseDifferences(oldRule, newRule).length) throw new Error("Response refinement self-test failed");
const baseline = process.argv[2];
for (const name of ["minimum", "type", "required", "description", "enum", "const"]) {
    const before = { type: "object", properties: { [name]: { type: "string" } } };
    const after = { type: "object", properties: { [name]: { type: "number" } } };
    if (!differences(before, after).length || !responseDifferences(before, after).length)
        throw new Error("Property name compatibility self-test failed: " + name);
}
{
    const before = { type: "object", properties: { properties: { type: "object", required: ["id"],
        properties: { id: { type: "string" } } } } };
    const after = structuredClone(before);
    after.properties.properties.required = [];
    if (!responseDifferences(before, after).length || !differences(after, before).length)
        throw new Error("Nested properties field compatibility self-test failed");
    const definitions = { $defs: { description: { type: "string" }, minimum: { type: "integer" } } };
    const changed = structuredClone(definitions);
    changed.$defs.description.type = "number";
    if (!differences(definitions, changed).length || !responseDifferences(definitions, changed).length)
        throw new Error("Definition name compatibility self-test failed");
    const predicate = { not: { properties: { enum: { const: [1, 2] } } } };
    const reordered = { not: { properties: { enum: { const: [2, 1] } } } };
    if (!differences(predicate, reordered).length || !responseDifferences(predicate, reordered).length)
        throw new Error("Predicate property identity self-test failed");
    const inherited = JSON.parse('{"type":"object","properties":{"constructor":{"type":"string"},"toString":{"type":"string"}}}');
    const empty = { type: "object", properties: {} };
    if (!differences(inherited, empty).length || !differences(empty, inherited).length
        || !responseDifferences(inherited, empty).length
        || !responseDifferences({ ...empty, additionalProperties: false }, { ...inherited, additionalProperties: false }).length)
        throw new Error("Inherited property name compatibility self-test failed");
}
for (const [closed, open, value] of [["minimum", "exclusiveMinimum", 1], ["maximum", "exclusiveMaximum", 5]]) {
    const inclusive = { type: "number", [closed]: value }, exclusive = { type: "number", [open]: value };
    if (!differences(inclusive, exclusive).length || differences(exclusive, inclusive).length
        || !responseDifferences(exclusive, inclusive).length || responseDifferences(inclusive, exclusive).length)
        throw new Error("Numeric endpoint compatibility self-test failed");
}
if (differences({ enum: [{ a: 1, b: [2] }] }, { enum: [{ b: [2], a: 1 }] }).length
    || responseDifferences({ enum: [[1, 2]] }, { enum: [[1, 2]] }).length
    || !responseDifferences({ enum: [[1, 2]] }, { enum: [[2, 1]] }).length
    || !differences({ enum: [{ x: true }] }, { enum: [{ x: 1 }] }).length)
    throw new Error("Compound JSON enum compatibility self-test failed");
if (!differences({ const: { a: 1 } }, { const: { a: 1, b: 2 } }).length
    || !responseDifferences({ const: { a: 1 } }, { const: { a: 1, b: 2 } }).length
    || differences({ const: { a: 1, b: 2 } }, { const: { b: 2, a: 1 } }).length)
    throw new Error("Compound JSON const compatibility self-test failed");
if (!differences({ enum: [{ required: ["a", "b"] }] }, { enum: [{ required: ["b", "a"] }] }).length
    || !responseDifferences({ const: { anyOf: [1, 2] } }, { const: { anyOf: [2, 1] } }).length)
    throw new Error("JSON instance array order compatibility self-test failed");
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
            issues.push(...(name === "common.json" ? commonDifferences(previous, next, name)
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
            for (const [action, form] of Object.entries(route.action_response_forms || {})) {
                // A text schema preserves the wire representation while adding validation.
                const textRefinement = form === "raw_text" && target.action_response_schemas?.[action]?.type === "string";
                if (target.action_response_forms?.[action] !== form && !textRefinement)
                    issues.push(key + "/" + action + " response form changed");
            }
            for (const [action, schema] of Object.entries(route.action_response_schemas || {})) {
                const next = target.action_response_schemas?.[action];
                if (!next) issues.push(key + "/" + action + " response schema removed");
                else issues.push(...responseDifferences(schema, next, key + "/" + action + "/response"));
            }
            // A newly specialized response replaces the old default for an
            // existing action or path. Compare against that effective baseline.
            for (const [action, schema] of Object.entries(target.action_response_schemas || {})) {
                if (route.actions?.includes(action) && !route.action_response_schemas?.[action]
                    && !route.action_response_forms?.[action] && route.response_schema)
                    issues.push(...responseDifferences(route.response_schema, schema, key + "/" + action + "/response"));
            }
            for (const [endpoint, schema] of Object.entries(route.path_request_schemas || {})) {
                const next = target.path_request_schemas?.[endpoint];
                if (!next) issues.push(key + "/" + endpoint + " request schema removed");
                else issues.push(...differences(schema, next, key + "/" + endpoint + "/request"));
            }
            for (const [endpoint, methods] of Object.entries(route.path_method_effects || {})) {
                for (const [method, effect] of Object.entries(methods)) {
                    if (target.path_method_effects?.[endpoint]?.[method] !== effect)
                        issues.push(key + "/" + endpoint + "/" + method + " effect changed");
                }
            }
            // A newly published path constraint may narrow the previous
            // structural contract. Review even if runtime checks already exist.
            for (const endpoint of Object.keys(target.path_request_schemas || {})) {
                if (!route.path_request_schemas?.[endpoint])
                    issues.push(key + "/" + endpoint + "/request added constraint");
            }
            for (const [endpoint, schema] of Object.entries(route.path_response_schemas || {})) {
                const next = target.path_response_schemas?.[endpoint];
                if (!next) issues.push(key + "/" + endpoint + " response schema removed");
                else issues.push(...responseDifferences(schema, next, key + "/" + endpoint + "/response"));
            }
            for (const [endpoint, schema] of Object.entries(target.path_response_schemas || {})) {
                if (!route.path_response_schemas?.[endpoint] && route.response_schema)
                    issues.push(...responseDifferences(route.response_schema, schema, key + "/" + endpoint + "/response"));
            }
            if (route.response_schema && !target.response_schema) issues.push(key + " response schema removed");
            else if (route.response_schema) issues.push(...responseDifferences(route.response_schema, target.response_schema, key + "/response"));
        }
    }
    if (issues.length) { console.error(issues.join("\n")); process.exitCode = 1; }
    else console.log("No structural contract changes detected.");
}
