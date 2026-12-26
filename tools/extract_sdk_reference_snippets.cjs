const fs = require("node:fs");
const path = require("node:path");
const [reference, directory] = process.argv.slice(2);
const text = fs.readFileSync(reference, "utf8");
fs.mkdirSync(directory, { recursive: true });
const counts = { c: 0, cpp: 0 };
const sources = [];
for (const match of text.matchAll(/^```(c|cpp)\r?\n([\s\S]*?)^```[ \t]*\r?$/gm)) {
    const [, language, code] = match;
    const name = `example_${language}_${counts[language]++}.${language}`;
    const context = language === "cpp" && code.includes("library.Execute(") && !code.includes("hermit::Library library")
        ? 'hermit::Library library{ "hermit_library.dll" };\n' : "";
    const source = language === "cpp" ? `#include <hermit/library.hpp>\n#include <iostream>\nvoid example_${counts.cpp}() {\n${context}${code}\n}\n` : code;
    fs.writeFileSync(path.join(directory, name), source);
    sources.push(name);
}
if (counts.c < 1 || counts.cpp < 2) throw new Error("Missing API reference snippets");
fs.writeFileSync(path.join(directory, "sources.cmake"), `set(sources ${sources.join(" ")})\n`);
