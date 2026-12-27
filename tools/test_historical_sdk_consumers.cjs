// Exercise historical-header consumers against the installed DLL and a local server.
const http = require("node:http");
const { spawn } = require("node:child_process");
const [dll, ...consumers] = process.argv.slice(2);
if (!dll || consumers.length !== 2) throw new Error("Expected DLL and C/C++ consumers");
const observed = [];
const server = http.createServer((req, res) => {
    observed.push([req.method, req.url]);
    res.writeHead(200, { "Content-Type": "application/octet-stream" });
    res.end(req.url === "/test" ? "fixture" : "stream-data");
});
function run(consumer, port) {
    return new Promise((resolve, reject) => {
        const child = spawn(consumer, [dll, String(port)], { stdio: "inherit" });
        const timer = setTimeout(() => child.kill(), 15000);
        child.once("error", reject);
        child.once("close", code => {
            clearTimeout(timer);
            if (code === 0) resolve();
            else reject(new Error(`Historical consumer failed: ${consumer} (${code})`));
        });
    });
}
async function main() {
    await new Promise((resolve, reject) => { server.once("error", reject); server.listen(0, "127.0.0.1", resolve); });
    try {
        for (const consumer of consumers) {
            const start = observed.length;
            await run(consumer, server.address().port);
            if (JSON.stringify(observed.slice(start)) !== JSON.stringify([["GET", "/test"], ["GET", "/stream"]]))
                throw new Error("Unexpected historical consumer requests");
        }
        console.log("Historical C/C++ consumers: success, cancellation and release verified");
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
