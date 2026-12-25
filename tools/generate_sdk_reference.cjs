const fs = require("node:fs");
const path = require("node:path");
const root = path.resolve(__dirname, "..");
const names = ["DLL_API_REFERENCE.md", "DLL_OPERATION_REFERENCE.md", "DLL_ACTION_REFERENCE.md",
    "DLL_MODEL_ACTIONS.md", "DLL_BACKEND_CONTRACTS.md", "DLL_COMPATIBILITY.md",
    "DLL_QUICKSTART.md", "DLL_OPERATION_GUIDE.md", "DLL_EXAMPLES.md", "DLL_EXAMPLE_INDEX.md"];
const dir = path.join(root, "library/reference");
if (!process.argv.includes("--check")) fs.mkdirSync(dir, { recursive: true });
for (const name of names) {
    let content = fs.readFileSync(path.join(root, "docs", name), "utf8").replace(/\r\n/g, "\n");
    content = content.replace(/\[([^\]]+)\]\(([^)]+)\)/g, (whole, label, target) => {
        if (/^https?:/.test(target) || target.startsWith("#")) return whole;
        const example = target.match(/library\/examples(?:\/(.*))?$/);
        if (example) return `[${label}](../examples/${example[1] || ""})`;
        if (target.includes("library/contracts")) return `[${label}](../contracts/)`;
        const [file, anchor] = target.split("#");
        const base = path.basename(file);
        return names.includes(base) ? `[${label}](${base}${anchor ? "#" + anchor : ""})` : label;
    });
    if (name === "DLL_EXAMPLES.md") {
        const start = content.indexOf("## build");
        const end = content.indexOf("## C と C++", start);
        if (start < 0 || end < 0) throw new Error("Missing SDK example build section");
        content = content.slice(0, start) + `## build

Hermit package に対応する C/C++ toolchain と Boost filesystem を用意します。
隣接する [consumer project](../examples/) を install prefix で構成します。
DLL と同じアーキテクチャと互換性のある toolchain を使用します。

\`\`\`powershell
cmake -S <install-prefix>/share/Hermit/examples -B <consumer-build> -DCMAKE_PREFIX_PATH=<install-prefix>
cmake --build <consumer-build> --config Release
\`\`\`

` + content.slice(end);
        content = content.replace(/\[入力集\]\(\.\.\/examples\/requests.jsonl\)/g, "[入力集](../examples/requests.jsonl)");
        content = content.replace("library/examples/requests.jsonl 1", "<install-prefix>/share/Hermit/examples/requests.jsonl 1");
        content = content.replace(/\$dll = "[^"]*"/, '$dll = "<install-prefix>/bin/hermit_library.dll"')
            .replace(/\$exe = "[^"]*"/, '$exe = "<consumer-build>/hermit_execute_example.exe"');
        const verification = content.indexOf("## 検証");
        if (verification >= 0) content = content.slice(0, verification) +
            "## 検証\n\n配布 SDK の `validate.cjs` と `contracts/index.json` で入力と操作索引を確認できます。\n";
        content = content.replace("索引の番号", "契約索引の example_lines の番号")
            .replace("行番号は索引と同じ1始まりです。", "契約索引の example_lines は1始まりです。")
            .replace("& $exe $dll <install-prefix>/share/Hermit/examples/requests.jsonl 1", '& $exe $dll "<install-prefix>/share/Hermit/examples/requests.jsonl" 1');
    }
    if (name === "DLL_QUICKSTART.md") {
        const start = content.indexOf("## 配布物");
        const end = content.indexOf("## consumer の構成", start);
        if (start < 0 || end < 0) throw new Error("Missing SDK quickstart section");
        content = content.slice(0, start) + `## 配布物

配布された header、DLL、runtime 依存、CMake 設定を使用します。
DLL と header は同じ配布物を使用してください。[SDK guide](../SDK_GUIDE.md) を参照してください。

` + content.slice(end);
        content = content.replace("[library/examples](../examples/)", "[配布 examples](../examples/)")
            .replace("- [API リファレンス]", "- [実行サンプル](DLL_EXAMPLES.md)\n- [API リファレンス]");
    }
    if (name === "DLL_EXAMPLE_INDEX.md") {
        content = content.replace("用途別の入力は サンプル索引 から選べます。", "用途別の入力は以下の表から選べます。");
    }
    const destination = path.join(dir, name);
    const prose = content.replace(/^```[^\n]*\n[\s\S]*?^```[^\n]*/gm, "");
    for (const match of prose.matchAll(/\]\(([^)]+)\)/g)) {
        const target = match[1].split("#")[0];
        if (!target || /^https?:/.test(target)) continue;
        const resolved = path.resolve(dir, target);
        // The generated files and the installed examples are present in the source tree.
        if (!names.some(n => resolved === path.join(dir, n))
            && !(resolved === path.join(dir, "../SDK_GUIDE.md"))
            && !fs.existsSync(resolved)) throw new Error("Broken SDK reference link " + name + " " + target);
    }
    if (process.argv.includes("--check")) {
        if (!fs.existsSync(destination) || fs.readFileSync(destination, "utf8").replace(/\r\n/g, "\n") !== content)
            throw new Error("Stale SDK reference " + name);
    } else fs.writeFileSync(destination, content);
}
