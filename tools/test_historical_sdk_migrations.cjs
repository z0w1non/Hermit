const assert = require("node:assert/strict");
const test = require("node:test");
const { migrationCandidate } = require("./test_historical_sdk_examples.cjs");

test("hosted authentication migration preserves supported request fields", () => {
    for (const operation of ["usage", "balance"]) {
        for (const host of [undefined, "https://ollama.com", "https://ollama.com/"]) {
            const request = { backend: "ollama", operation, ...(host && { host }) };
            const result = migrationCandidate(request);
            assert.equal(result.host, "https://ollama.com");
            assert.equal(result.api_key, "REPLACE_API_KEY");
            assert.equal(request.api_key, undefined);
        }
        assert.equal(migrationCandidate({ backend: "ollama", operation, host: "http://localhost" }), null);
        assert.equal(migrationCandidate({ backend: "ollama", operation,
            parameters: { http_path: "/api/" + operation } }), null);
    }
});

test("admin migration preserves action and does not invent other migrations", () => {
    const request = { backend: "koboldcpp", operation: "admin-state", action: "save", body: { slot: 0 } };
    assert.deepEqual(migrationCandidate(request), { ...request, api_key: "REPLACE_ADMIN_KEY" });
    assert.equal(migrationCandidate({ backend: "unknown", operation: "save" }), null);
});
