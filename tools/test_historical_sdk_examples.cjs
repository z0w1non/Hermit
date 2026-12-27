// Compare historical example requests with the current SDK validator.
// Repository history is a development baseline, not a published release.
const { execFileSync } = require("node:child_process");
const { check } = require("../library/validate.cjs");
function migrationCandidate(request) {
    const candidate = { ...request };
    if (request.backend === "ollama" && ["usage", "balance"].includes(request.operation)
        && !request.api_key && (!request.host || /^https:\/\/ollama\.com\/?$/i.test(request.host))
        && !request.parameters?.http_path) {
        candidate.host = "https://ollama.com";
        candidate.api_key = "REPLACE_API_KEY";
    } else if (request.backend === "koboldcpp" && request.operation === "admin-state" && !request.api_key) {
        candidate.api_key = "REPLACE_ADMIN_KEY";
    } else return null;
    return check(candidate) ? candidate : null;
}
module.exports = { migrationCandidate };
if (require.main === module) {
    const revision = process.argv[2];
    if (!revision || !/^[a-f0-9]{7,40}$/i.test(revision)) throw new Error("Supply a Git commit ID");
    const text = execFileSync("git", ["show", revision + ":library/examples/requests.jsonl"],
        { encoding: "utf8", maxBuffer: 16 * 1024 * 1024 });
    let total = 0;
    const rejected = [];
    const migrations = [];
    for (const [index, line] of text.split(/\r?\n/).entries()) {
        if (!line.trim()) continue;
        const request = JSON.parse(line);
        ++total;
        // Examples use file placeholders, which consumers replace before validation.
        if (request.data_base64?.startsWith("@file:")) request.data_base64 = "YQ==";
        if (request.media) for (const [name, value] of Object.entries(request.media))
            if (value.startsWith("@file:")) request.media[name] = "YQ==";
        if (!check(request)) {
            rejected.push({ line: index + 1, backend: request.backend, operation: request.operation, action: request.action });
            // Provide a reviewable migration only for the known authentication changes.
            // Credentials and endpoints must be supplied by the consumer at runtime.
            const candidate = migrationCandidate(request);
            if (candidate) migrations.push({ line: index + 1, request: candidate });
        }
    }
    console.log(JSON.stringify({ total, rejected, migrations }, null, 2));
    if (rejected.length) process.exitCode = 1;
}
