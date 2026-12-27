const http = require("node:http");
const { spawn, spawnSync } = require("node:child_process");
const [consumer, library] = process.argv.slice(2);
let requests = 0;
let failRequest = false;
const server = http.createServer((request, response) => {
    ++requests;
    if (request.method !== "GET" || request.url !== "/api/tags") {
        response.writeHead(404).end();
        return;
    }
    if (failRequest) {
        response.writeHead(500, { "Content-Type": "application/json" }).end('{"error":"private fixture detail"}');
        return;
    }
    response.writeHead(200, { "Content-Type": "application/json" }).end('{"models":[]}');
});
server.on("error", error => { console.error(error.message); process.exitCode = 1; });
server.listen(0, "127.0.0.1", () => {
    const child = spawn(consumer, [library, String(server.address().port)], { stdio: ["ignore", "pipe", "pipe"] });
    let output = "";
    child.stdout.setEncoding("utf8").on("data", chunk => { output += chunk; });
    child.stderr.resume();
    const timer = setTimeout(() => child.kill(), 20000);
    child.on("error", () => { process.exitCode = 1; });
    child.on("close", code => {
        clearTimeout(timer);
        if (code !== 0 || requests !== 1 || output !== '{"models":[]}') {
            console.error("SDK guide consumer failed");
            process.exitCode = 1;
        }
        const missing = spawnSync(consumer, [library + ".missing", "11434"],
            { encoding: "utf8", timeout: 15000 });
        if (missing.error || missing.status !== 1 || missing.stdout ||
            missing.stderr.trim() !== "Unable to load or execute Hermit.") {
            console.error("SDK guide exposed an unexpected library load diagnostic");
            process.exitCode = 1;
        }
        failRequest = true;
        const failed = spawn(consumer, [library, String(server.address().port)], { stdio: ["ignore", "pipe", "pipe"] });
        let stdout = "", stderr = "";
        failed.stdout.setEncoding("utf8").on("data", chunk => { stdout += chunk; });
        failed.stderr.setEncoding("utf8").on("data", chunk => { stderr += chunk; });
        const failureTimer = setTimeout(() => failed.kill(), 20000);
        failed.on("error", () => { process.exitCode = 1; });
        failed.on("close", status => {
            clearTimeout(failureTimer);
            server.close();
            if (status !== 1 || requests !== 2 || stdout || !/^Hermit status \d+, HTTP 500\s*$/.test(stderr)) {
                console.error("SDK guide exposed an unexpected backend failure diagnostic");
                process.exitCode = 1;
            }
        });
    });
});
