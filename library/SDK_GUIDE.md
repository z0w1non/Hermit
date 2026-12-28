# Hermit SDK

For Ollama usage grouped by model, `checkResult` checks that bucket groups follow the unique model selection in totals. Inactive models may be omitted from a bucket.

Ollama usage and balance timestamps must be valid UTC dates and times ending in `Z`. Fractional seconds are accepted.

Use the installed C header `hermit/abi.h` or the C++20 header `hermit/library.hpp`. Load the shared library with the C++ wrapper, or import the `hermit_get_api_v1` alias with Boost.DLL. Keep the library loaded until all calls and results are released.

```cpp
#include <hermit/library.hpp>
#include <iostream>

int main(int argc, char** argv)
{
    if (argc != 3) return 2;
    try
    {
        hermit::Library library{ argv[1] };
        hermit::LibraryRequest request;
        request.backend = "ollama";
        request.operation = "models";
        request.host = "127.0.0.1";
        request.port = argv[2];
        const auto result = library.Execute(request);
        if (result.status != HERMIT_OK)
        {
            std::cerr << "Hermit status " << result.status << ", HTTP " << result.http_status << '\n';
            return 1;
        }
        std::cout << result.data;
    }
    catch (const std::exception&)
    {
        std::cerr << "Unable to load or execute Hermit.\n";
        return 1;
    }
}
```

Run this example with the library path and the local Ollama port, for example
`consumer hermit_library.dll 11434`.

Configure a CMake consumer with `find_package(Hermit CONFIG REQUIRED)` and link `hermit::cpp`. Set `CMAKE_PREFIX_PATH` to the installation prefix and make the runtime DLL dependencies available. The C interface needs the ABI header and the imported function table. Verify version 1, table size, and non-null function pointers before use.

## Requests

For Style-Bert-VITS2 Editor, use the `request` examples with the Editor server port (normally 5000). The examples cover text conversion, model information, synthesis and dictionary operations. Replace model paths and the dictionary UUID before use. Use the returned audio as bytes and `checkBytes` to validate its WAV container.

The single-line synthesis endpoint accepts `speaker`. The upstream multi-line endpoint does not pass it to inference, so omit it or use null in each line.

Pass UTF-8 JSON to `execute` with its byte length, up to 128 MiB. The C++ string overload accepts the same JSON. The structured overload serializes its fields into the same envelope. Start with `{"backend":"ollama","operation":"models"}`. The default host is localhost, the port is backend-specific, and timeouts are 10 and 300 seconds. An explicit port is a decimal string from 1 to 65535. Explicit timeouts are integers from 1 to 2147483 seconds.

The installed `share/Hermit/contracts/common.json` defines the envelope, parameter types and mutually exclusive fields. Select the matching backend JSON in the same directory for operation and action constraints. Keep the files together so relative references resolve. The schemas describe Hermit fields and selected validation rules. Backend-specific `body` values and response bytes can depend on the server version, model and extensions. Consult the backend's API documentation and the installed reference for these fields. Schema validation does not guarantee server support or replace runtime validation.

The installed `contracts/index.json` lists routes, actions and one-based line numbers in `examples/requests.jsonl`. Replace example model names, IDs and file markers before execution. Examples for authenticated operations require a runtime credential. The `reference` directory contains the operation and migration references.

With Node.js, validate a request from standard input using `node validate.cjs` in the installed Hermit data directory. Exit codes are 0 for accepted, 1 for rejected and 2 for invalid input or a validator error. Structured and JSON-string bodies receive the same schema checks. The SDK performs additional parsing and runtime checks, including rejection of duplicate JSON keys. To validate a JSON response, use `node validate.cjs --response <backend> <operation> [action]`. Binary and callback results require separate checks. The module also exports `check`, `load` and `valid` for use from JavaScript.

The installed `examples/validate_request.cjs` reads a request from standard input, validates it and prints the selected route's effect and retry guidance. It exits with the same status as the validator and performs no network request.

For a rejected request, the example writes a fixed JSON diagnostic to stderr. The `hint` can be `expected_object`, `check_connect_timeout`, `check_request_timeout`, `remove_conflicting_fields`, `check_backend_and_operation`, `check_action` or `check_request_schema`. The last hint directs the caller to the selected schema. Hints identify checks to perform and may not identify every invalid field. Invalid JSON or a validator failure exits with 2 without a request diagnostic. No request values are included in the hints.

For offline operation discovery, run `node examples/discover_operations.cjs` in the installed Hermit data directory. Add a backend name to list its operations, or add both a backend and an operation to obtain the route metadata and request schema. For example, `node examples/discover_operations.cjs ollama models` shows the response format, retry guidance and example line numbers. Add an action as the third argument to obtain its selected response format and retry guidance. Exit codes are 0 for success, 1 for an unknown backend, operation or action, and 2 for an invocation or file error.

The returned `request_schema` is the selected branch of `contracts/<backend>.json`. Its references resolve relative to that file. Read it together with `contracts/common.json` for required fields, alternatives and conditional constraints. Action-specific requirements can be conditional. The example line numbers refer to `examples/requests.jsonl`. Validate the completed request with `node examples/validate_request.cjs` before calling the SDK. Discovery and validation do not contact the server.

Append `--schemas` to include response schemas and any path-specific request and response schemas. For example, `node examples/discover_operations.cjs style-bert-vits2 request --schemas` exposes the Editor contracts. With an action, the selected action also includes its response schema when available.

For example, select Ollama models, validate the request and then use the installed execute example with the indicated request line. In PowerShell, the validation step can be run as follows.

```powershell
node examples/discover_operations.cjs ollama models
'{"backend":"ollama","operation":"models"}' | node examples/validate_request.cjs
```

Continue only when validation exits with 0. Use the reported example line in `hermit_execute_example` with the matching DLL and request file. Check the SDK status and HTTP status before using the result.

With the consumer built, set `$consumer` and `$dll` to their paths and `$port` to the local Ollama port (normally 11434). The following runs the selected example from the installed Hermit data directory.

```powershell
$routeJson = node examples/discover_operations.cjs ollama models
if ($LASTEXITCODE -ne 0) { throw 'Discovery failed' }
$route = $routeJson | ConvertFrom-Json
'{"backend":"ollama","operation":"models"}' | node examples/validate_request.cjs
if ($LASTEXITCODE -ne 0) { throw 'Validation failed' }
& $consumer $dll examples/requests.jsonl $route.example_lines[0] --host 127.0.0.1 --port $port
if ($LASTEXITCODE -ne 0) { throw 'Execution failed' }
```

For long-running requests, set positive `connect_timeout` and `request_timeout` values in seconds when the defaults are unsuitable. Streaming callbacks may already have received partial data when a call fails or is cancelled. Keep partial output separate from a completed result. Cancellation does not guarantee that server work stopped. After a timeout or cancellation, check the route's retry advice and inspect server state before repeating a state-changing request. The SDK does not automatically retry it.

Use `node validate.cjs --result` with an object containing `request` and `response` to check both the response schema and supported relationships. These include embedding dimensions and counts, batch chat indices, rerank indices and speech batch totals. For vLLM server actions, the validator also checks fault-tolerance request IDs, weight version acknowledgments and the requested weight-checker result. The exported `checkResult` returns null when no JSON response schema is available. These checks do not assess generated content quality.

For a successful vLLM `video-delete` with no response body, pass an empty string to `checkResult` or `--result`. When the JSON response includes an ID, it must match `parameters.video_id`.

Responses stream validation also checks that a terminal event agrees with the response status when supplied. For complete captured chat, Responses, vLLM token-generation, or llama.cpp native completion and infill streams, use `node validate.cjs --stream` with `request` and `data_base64`, or call `checkStream(request, bytes)` from JavaScript. Concatenate callback bytes before validation. The validator checks NDJSON or SSE framing, terminal events, OpenAI chat deltas and usage counts, vLLM token choices and mode-specific deltas, and LM Studio native chat event ordering and results. For vLLM duplex, it checks session ordering, increasing event sequences, audio delta encoding and completed response status before graceful close. It returns null for unsupported operations. Runtime validation remains authoritative for backend-specific event fields. Cancelled or truncated streams are not complete streams and fail this check.

For vLLM Responses streams, every event must have a nonnegative integer sequence number and consecutive events must advance by one. A new stream starts with `response.created` at sequence zero. A resumed stream must start after the requested `starting_after` value.

For llama.cpp `tts`, `checkBytes` checks the WAV signature or the even byte length of PCM/PCM16. Multipart requests with `data_base64` allow either format. The SDK does not receive the response media type in this check.

For Ollama and llama.cpp `speech`, `checkBytes` checks the WAV signature or the even byte length of PCM according to `response_format`. Streaming callbacks carry audio chunks and the successful result contains the assembled audio. Do not concatenate both outputs.

For vLLM speech SSE, `checkStream` requires a consistent sample rate and channel count across audio deltas.

It also checks the assembled WAV signature or even PCM byte length. This check does not decode or verify the full audio file.

For JSON `tts`, set `body.stream` to true and provide a callback to receive audio chunks. Returning false cancels the request. Multipart `tts` can also use a callback, since the form is opaque to Hermit. The final successful result contains the collected audio bytes.

For llama.cpp `stream` requests with `path: "/tools"`, `checkStream` checks SSE JSON chunks and the final `done` event. A valid terminal event may contain an `error` string. Inspect it to determine whether the tool succeeded. The server may remove this internal endpoint in future versions.

Some index entries include a `response_schema` for successful JSON results. These schemas describe the default route and format unless their description states otherwise. Endpoint overrides, streaming and binary results require operation-specific checks. The schemas do not enforce relationships between request and response, such as matching result counts.

When a route includes `path_response_schemas`, `checkResult` selects the schema using `request.parameters.http_path`. LM Studio models and chat support this selection. The `--response` command checks the default schema.

For operations with action-specific responses, look up the selected action in `action_response_schemas` when present. Actions without a schema may return text, binary data, an empty result, or a backend-dependent response. Check the backend documentation and the operation guide before parsing.

When `action_response_forms` contains the selected action, use that format in place of the route-level `response`. A `server_bytes` value preserves the backend response body without assuming JSON.

The index's `response` distinguishes raw media bytes, base64 file arrays, named file arrays, audio arrays and structured video results. For raw media, consume the result as bytes using the reported length. For encoded results, parse JSON and decode the base64 fields. Callback data remains valid only during the callback.

The index's `effects` and optional `action_effects` describe known server state changes. An `operation_dependent` value requires checking the selected backend route. Even read-only requests may consume compute resources. Do not automatically retry state-changing operations after a timeout without checking server state.

The index's `retry_advice` and `action_retry_advice` distinguish `retry_if_still_needed` from `inspect_state_before_retry`. A timeout or cancellation can occur after the server accepted a request. Check the selected action and server state before retrying a state-changing or operation-dependent request. These fields provide guidance to the caller.

For documented generic request paths, `validate_request.cjs` also resolves method/path pairs. The `path_method_effects` entry is available through discovery with `--schemas`. Unknown paths, query strings and unexpected request bodies retain the operation-level guidance.

The index's `callback` indicates whether a streaming callback is required, unused, or depends on the selected operation and request. For `operation_dependent`, consult the operation reference and backend contract. Supply a callback for streaming requests and return false to cancel. Callback bytes may be split across transport chunks.

The installed `examples` directory is a standalone CMake consumer project. Configure it with the installation prefix in `CMAKE_PREFIX_PATH`, then build it with a compatible toolchain and Boost. Run `hermit_c_example <dll> --check` or `hermit_consumer <dll> --check` for local ABI checks. The execute example accepts a DLL path, the request file, a one-based line number and optional host, port, key environment variable, media files, streaming and output arguments. Run it without arguments for usage.

The adjacent `invalid-requests.jsonl` contains rejection examples. Execute a line with the same tool to observe the invalid-request status before connecting to a backend.

Start with `reference/DLL_QUICKSTART.md`, then use `reference/DLL_OPERATION_GUIDE.md` and `reference/DLL_EXAMPLES.md` for request patterns. The source-tree paths in those documents refer to the source distribution. In the installed package, use the adjacent `examples` directory and the commands above.

Specify `body` or `body_json`, never both. The same rule applies to headers, inputs and tokens and their JSON-string forms. Binary input uses base64. Media entries map safe basenames to base64. Replace `@file:` placeholders in the example requests with actual base64 before validation or execution. For authentication, supply `api_key` securely at runtime. For generic HTTP or WebSocket operations, specify a local path. WebSocket messages contain either text or binary_base64, with text frames first. For generate and responses, nonempty top-level model and prompt values must agree with corresponding body fields when present. For responses, provide a nonempty model and a string or array input through the top-level fields or body. The top-level prompt supplies input.

Additional HTTP headers must have valid token names and string values without control characters other than tab. Names are case-insensitively unique. `Host`, `Content-Length`, `Transfer-Encoding`, `Connection`, and `Content-Type` are reserved. When `api_key` is provided, omit `Authorization` from additional headers. Text Generation Web UI Messages uses `X-Api-Key` for this credential instead.

Generic request, stream and WebSocket paths must start with a single slash. Fragments, whitespace, backslashes, malformed percent escapes and path traversal, including nested percent-encoded traversal, are rejected. Query values may contain encoded slashes and dots.

Generic HTTP request and stream operations accept GET, POST, PUT, PATCH, DELETE, HEAD and OPTIONS. JSON bodies must be objects or arrays. Use `data_base64` for a nonempty binary body and omit `body` and `body_json` when supplying it. Content-Type must not contain control characters.

WebSocket handshakes require GET and no HTTP body. WebSocket upgrade and `Sec-WebSocket-*` handshake headers are reserved. Text frames must contain JSON objects with unique keys. Send text frames before binary frames. Stable Diffusion WebUI does not accept binary WebSocket input. A handshake-only request does not accept messages or a receive count.

The validator rejects cyclic objects and JSON nested beyond 128 levels. The limit also applies to JSON-string fields when they are parsed. Strings must contain valid Unicode, and numbers must be finite. Use plain JSON objects and dense arrays for request values.

## Results and lifetime

Check status and HTTP status separately. Status 0 is success, 1 invalid request, 2 backend error, 3 internal error, and 4 cancellation. HTTP status is zero when unavailable. Data may contain arbitrary bytes and is not NUL-terminated. Release every C result with the originating table's release function. The C++ wrapper releases it automatically.

A WebSocket upgrade rejected with an HTTP response reports status 2 and the received HTTP status. A successful upgrade requires HTTP 101.

Use the status to choose the next action.

| SDK status | Caller action |
| --- | --- |
| 0 | Consume the result and validate its format where a contract is available. |
| 1 | Correct the request using the schema and preflight example. |
| 2 | Inspect the HTTP status when available. Check connectivity, authentication or server state as appropriate. |
| 3 | Stop the workflow and investigate the internal failure. |
| 4 | Preserve any partial output separately and check server state before repeating a state-changing operation. |

The execute example writes status information to stderr and result data to stdout or the requested output file. The output file must not already exist. It is created exclusively. A failed stream can leave partial data in that destination. The example does not mark that data as complete.

The example writes callback chunks and the final result to the same destination by default. For speech or TTS operations that return assembled audio, use `--stream --discard-chunks` to write only the final audio. For operations that return their data only through callbacks, use `--stream` alone.

For streaming, supply a callback. The data pointer or view remains valid only during that callback. Return zero from C or false from C++ to cancel. Cancellation does not guarantee that the server stops work. C++ callback exceptions are rethrown after result release. Do not throw across the C boundary.

## Compatibility

The ABI version identifies the Hermit table, independently of the backend API version. Check the operation against the installed backend schema and the server's supported version. Rebuild C++ consumers against updated headers and keep the DLL and its headers from the same distribution. See the installed reference for operation and action details and migration guidance.
