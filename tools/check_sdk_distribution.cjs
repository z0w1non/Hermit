const fs = require("node:fs");
const path = require("node:path");
const directory = path.resolve(process.argv[2] || "library");
const references = path.join(directory, "reference");
for (const name of fs.readdirSync(references).filter(name => name.endsWith(".md"))) {
    const text = fs.readFileSync(path.join(references, name), "utf8")
        .replace(/^\x60\x60\x60[^\n]*\n[\s\S]*?^\x60\x60\x60[^\n]*/gm, "");
    for (const match of text.matchAll(/\]\(([^)]+)\)/g)) {
        const target = match[1].split("#")[0];
        if (!target || /^https?:/.test(target)) continue;
        if (!fs.existsSync(path.resolve(references, target)))
            throw new Error("Missing distributed reference " + name + " " + target);
    }
}
console.log("Distributed SDK reference links verified.");
