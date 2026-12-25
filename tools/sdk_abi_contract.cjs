const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const header = path.join(root, "library/include/hermit/abi.h");
const output = path.join(root, "library/contracts/abi-v1.json");

// Preserve declaration order and types while ignoring comments and formatting.
function declarations(source) {
    const clean = source.replace(/\/\*[\s\S]*?\*\//g, " ").replace(/\/\/[^\n]*/g, " ");
    const result = {};
    for (const name of ["hermit_result_v1", "hermit_api_v1"]) {
        const match = clean.match(new RegExp("typedef\\s+struct\\s+" + name + "\\s*\\{([\\s\\S]*?)\\}\\s*" + name + "\\s*;"));
        if (!match) throw new Error("Missing ABI declaration " + name);
        result[name] = tokens(match[1]);
    }
    const status = clean.match(/enum\s+hermit_status_v1\s*\{([\s\S]*?)\}/);
    const chunk = clean.match(/typedef\s+int\s*\(\s*\*\s*hermit_chunk_v1\s*\)\s*\([^;]*\)\s*;/);
    const getter = clean.match(/typedef\s+const\s+hermit_api_v1\s*\*\s*hermit_get_api_v1\s*\([^;]*\)\s*;/);
    if (!status || !chunk || !getter) throw new Error("Missing ABI status, callback or getter");
    result.hermit_status_v1 = tokens(status[1]);
    result.hermit_chunk_v1 = tokens(chunk[0]);
    result.hermit_get_api_v1 = tokens(getter[0]);
    return result;
}
function tokens(value) {
    return value.match(/[A-Za-z_][A-Za-z_0-9]*|[0-9]+|[^\s]/g) || [];
}
module.exports = { declarations };
if (require.main === module) {
    const current = declarations(fs.readFileSync(header, "utf8"));
    const content = JSON.stringify(current, null, 2) + "\n";
    if (process.argv.includes("--compare-stdin")) {
        const previous = declarations(fs.readFileSync(0, "utf8"));
        if (JSON.stringify(previous) !== JSON.stringify(current)) {
            console.error("C ABI declarations differ.");
            process.exitCode = 1;
        } else console.log("C ABI declarations match.");
    } else if (process.argv.includes("--check")) {
        if (!fs.existsSync(output) || fs.readFileSync(output, "utf8").replace(/\r\n/g, "\n") !== content)
            throw new Error("Stale C ABI contract");
        console.log("C ABI contract verified.");
    } else fs.writeFileSync(output, content);
}
