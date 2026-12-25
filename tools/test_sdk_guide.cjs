const http = require("node:http");
const { spawn } = require("node:child_process");
const [consumer, library] = process.argv.slice(2);
let requests = 0;
const server = http.createServer((request, response) => {
    ++requests;
    if (request.method !== "GET" || request.url !== "/api/tags") {
        response.writeHead(404).end();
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
        server.close();
        if (code !== 0 || requests !== 1 || output !== '{"models":[]}') {
            console.error("SDK guide consumer failed");
            process.exitCode = 1;
        }
    });
});
