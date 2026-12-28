const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const { check } = require("../library/validate.cjs");
for (const file of ["DLL_OPERATION_GUIDE.md"]) {
    const text = fs.readFileSync(path.join(root, "docs", file), "utf8");
    let count = 0;
    for (const match of text.matchAll(/^```json\r?\n([\s\S]*?)^```[ \t]*\r?$/gm)) {
        if (!check(JSON.parse(match[1]))) throw new Error("Invalid documented request in " + file + " #" + (count + 1));
        ++count;
    }
    if (!count) throw new Error("Missing documented requests in " + file);
}
for (const name of ["DLL_API_REFERENCE.md", "DLL_OPERATION_GUIDE.md", "DLL_OPERATION_REFERENCE.md", "CPP_LIBRARY.md",
    "DLL_QUICKSTART.md", "DLL_COMPATIBILITY.md", "DLL_ACTION_REFERENCE.md", "DLL_BACKEND_CONTRACTS.md", "DLL_MODEL_ACTIONS.md"]) {
    const text = fs.readFileSync(path.join(root, "docs", name), "utf8");
    for (const match of text.matchAll(/```json\s*([\s\S]*?)```/g)) JSON.parse(match[1]);
    const prose = text.replace(/^```[^\n]*\n[\s\S]*?^```[^\n]*/gm, "");
    let columns = 0;
    for (const line of prose.split(/\r?\n/)) {
        if (!line.startsWith("|")) { columns = 0; continue; }
        const count = line.split(/(?<!\\)\|/).length - 2;
        if (!columns) columns = count;
        if (count !== columns) throw new Error(name + ": inconsistent table columns: " + line);
    }
    for (const match of prose.matchAll(/\]\(([^)]+)\)/g)) {
        const target = match[1].split("#")[0];
        if (target && !/^https?:/.test(target) && !fs.existsSync(path.resolve(root, "docs", target)))
            throw new Error(name + ": missing " + target);
    }
}
process.argv.push("--check");
require("./generate_dll_operation_reference.cjs");
require("./generate_dll_actions.cjs");
require("./check_sdk_example_coverage.cjs");
const { execFileSync } = require("node:child_process");
for (const [script, args] of [["generate_sdk_contracts.cjs", ["--check"]], ["check_sdk_schema_keywords.cjs", []], ["check_sdk_contracts.cjs", []],
    ["generate_sdk_reference.cjs", ["--check"]], ["check_sdk_compatibility.cjs", []], ["test_sdk_compatibility.cjs", []]])
    execFileSync(process.execPath, [path.join(__dirname, script), ...args], { stdio: "inherit" });

const abi = fs.readFileSync(path.join(root, "library/include/hermit/abi.h"), "utf8");
const cpp = fs.readFileSync(path.join(root, "library/include/hermit/library.hpp"), "utf8");
const reference = fs.readFileSync(path.join(root, "docs/DLL_API_REFERENCE.md"), "utf8");
for (const match of abi.matchAll(/\b(HERMIT_[A-Z_]+)\s*=|\b(hermit_(?:result|api|chunk|get_api)_v1)\b/g)) {
    const symbol = match[1] || match[2];
    if (!reference.includes(symbol)) throw new Error("Undocumented ABI symbol: " + symbol);
}
const request = cpp.split("struct LibraryRequest")[1].split("};\n\n")[0];
for (const match of request.matchAll(/\b(?:std::string|unsigned int)\s+([a-z_]+)\s*(?:\{|;)/g)) {
    if (!reference.includes(match[1])) throw new Error("Undocumented request field: " + match[1]);
}
