"""Regression tests for historical DLL evidence group resolution."""
import unittest
import json
import pathlib
import tempfile
import subprocess
import sys
import gzip
import importlib.util
from unittest.mock import patch
from live_evidence_groups import pending_optional_timeout, valid_duplex_natural, validate_check_version
from live_evidence_groups import attach_voice_fixture, valid_ollama_pprof, process_control_evidence_kind
from live_evidence_groups import case_fingerprint, dll_group, expected_probe_check, has_backend_cases, inventory_get_path, matches_case_fingerprint, matches_inventory_path, resolve_case_indices, superseded_result, valid_vllm_abort_response
from ollama_dll_fixture_cases import ACCOUNT_CASES, PROXY_CASES, LOCAL_CLOUD_CASES, LOCAL_WEB_CASES, fixture_definition
from comfy_agent_probe_cases import agent_dll_cases


class EvidenceGroupTests(unittest.TestCase):
    def test_llama_tools_catalog_contract(self):
        path = pathlib.Path(__file__).with_name("probe-live-operations.py")
        spec = importlib.util.spec_from_file_location("live_probe", path)
        probe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(probe)
        tool = {"tool": "get_info", "display_name": "Info", "type": "server",
                "permissions": {"write": False}, "definition": {"type": "function"}}
        self.assertTrue(probe.valid_llama_tools_catalog([tool]))
        self.assertTrue(probe.valid_llama_tools_catalog([{**tool, "type": "mcp", "mcp_server": "test"}]))
        for invalid in ({}, [], [tool, tool], [{**tool, "permissions": []}],
                        [{**tool, "permissions": {"write": 1}}], [{**tool, "type": "mcp"}],
                        [{**tool, "definition": None}], [{**tool, "tool": ""}]):
            self.assertFalse(probe.valid_llama_tools_catalog(invalid))

    def test_openpi_probe_validates_binary_stdout(self):
        path = pathlib.Path(__file__).with_name("probe-live-operations.py")
        spec = importlib.util.spec_from_file_location("live_probe", path)
        probe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(probe)
        request = {"backend": "vllm", "operation": "openpi-session"}
        events = [{"type": "policy_server_config"},
                  {"endpoint": "infer", "result": {"shape": [50, 32]}},
                  {"endpoint": "reset", "result": {"status": "reset successful"}}]
        payload = ("\n".join(map(json.dumps, events)) + "\n").encode("utf-8")
        with patch.object(probe, "validate_sdk_stream", return_value=True) as validate:
            self.assertTrue(probe.valid_openpi_stream(request, payload))
            validate.assert_called_once_with(request, payload)
            self.assertFalse(probe.valid_openpi_stream(request, b"invalid"))
        with patch.object(probe, "validate_sdk_stream", return_value=False):
            self.assertFalse(probe.valid_openpi_stream(request, payload))

    def test_voice_fixture_preserves_public_parameters(self):
        request = {"parameters": {"audio": "sample.wav", "voice": "test", "consent": "test"}}
        attach_voice_fixture(request, b"audio")
        self.assertEqual(request["parameters"], {"audio": "sample.wav", "voice": "test", "consent": "test"})
        self.assertEqual(request["media"], {"sample.wav": "YXVkaW8="})

    def test_comfy_agent_fingerprints_bind_request_and_check(self):
        definitions = agent_dll_cases()
        self.assertEqual([case["id"] for case in definitions], ["CU-049", "CU-050"])
        self.assertEqual(case_fingerprint(definitions[1]), case_fingerprint(agent_dll_cases()[1]))
        self.assertNotEqual(case_fingerprint(definitions[1]),
                            case_fingerprint(agent_dll_cases("different-workflow")[1]))
        self.assertFalse(matches_case_fingerprint({"case_sha256": case_fingerprint(definitions[0])},
                                                  {**definitions[0], "check": "different"}))

    def test_published_classifications_include_environment(self):
        path = pathlib.Path(__file__).with_name("summarize-live-evidence.py")
        spec = importlib.util.spec_from_file_location("summarize_live_evidence", path)
        summary = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(summary)
        rows = [{"id": "A", "evidence": [{"kind": "dll_operation", "status": "passed",
                                           "environment": "local_server"}]}]
        changed = [{"id": "A", "evidence": [{"kind": "dll_operation", "status": "passed",
                                              "environment": "loopback_fixture"}]}]
        self.assertNotEqual(summary.evidence_classifications(rows), summary.evidence_classifications(changed))

    def test_process_control_requires_observed_exit(self):
        self.assertEqual(process_control_evidence_kind({"valid": True, "exit": 1}), "expected_error")
        self.assertEqual(process_control_evidence_kind({"valid": False, "process_exit_verified": True}), "expected_error")
        self.assertEqual(process_control_evidence_kind({"valid": True, "process_exit_verified": True}), "dll_operation")

    def test_ollama_pprof_dll_group_is_explicit(self):
        self.assertEqual(dll_group("ollama-dll-pprof", "ollama", [], {}), "dll-live-ollama-pprof")

    def test_haru_native_dll_uses_duplex_definition(self):
        self.assertEqual(dll_group("vllm-omni-haru-native-dll", "vllm", [], {}),
                         "dll-live-vllm-omni-duplex")

    def test_ollama_pprof_checks_actual_payload_formats(self):
        samples = {"OLL-018": b"Types of profiles available: goroutine",
                   "OLL-047": b"ollama serve", "OLL-048": gzip.compress(b"profile"),
                   "OLL-049": b"num_symbols: 1\n", "OLL-050": b"go 1.26 trace\x00\x00"}
        for identifier, data in samples.items():
            self.assertTrue(valid_ollama_pprof(identifier, data))
            self.assertFalse(valid_ollama_pprof(identifier, b"<html>error</html>"))
        self.assertFalse(valid_ollama_pprof("OLL-048", b"\x1f\x8btruncated"))
        self.assertFalse(valid_ollama_pprof("OLL-049", b"num_symbols: invalid"))
        self.assertFalse(valid_ollama_pprof("unknown", b"ollama"))

    def test_response_lifecycle_requires_matching_step(self):
        for step in ("create", "create_stream", "retrieve", "cancel", "verify_cancel", "stream"):
            self.assertEqual(expected_probe_check({"response_step": step, "sdk_response": True}),
                             "dll_response_" + step)
        self.assertEqual(expected_probe_check({"response_step": "stream"}), "response_stream")
        self.assertEqual(expected_probe_check({"check": "dll_json"}), "dll_json")

    def test_ollama_fixture_fingerprints_bind_request_and_check(self):
        for cases in (ACCOUNT_CASES, PROXY_CASES, LOCAL_CLOUD_CASES, LOCAL_WEB_CASES):
            self.assertEqual(len(cases), len({case[0] for case in cases}))
            for case in cases:
                definition = fixture_definition(*case)
                result = {"case_sha256": case_fingerprint(definition)}
                self.assertTrue(matches_case_fingerprint(result, definition))
                self.assertFalse(matches_case_fingerprint(result, {**definition, "check": "changed"}))
                self.assertFalse(matches_case_fingerprint(result, {**definition, "dll_request": {}}))

    def test_indices_resolve_seeds_duplicates_and_filtered_backend(self):
        cases = [{"id": "seed", "seed": True},
                 {"id": "A", "dll_request": {"backend": "one"}},
                 {"id": "B", "dll_request": {"backend": "two"}},
                 {"id": "A", "dll_request": {"backend": "one"}, "check": "second"}]
        results = [{"id": "A"}, {"id": "A"}]
        self.assertEqual(resolve_case_indices(cases, results, "one"), [1, 3])
        self.assertEqual(resolve_case_indices(cases, [{"id": "A", "case_index": 0},
                                                      {"id": "A", "case_index": 1}], "one"), [1, 1])
        self.assertEqual(resolve_case_indices(cases, [{"id": "missing", "case_index": 99}], "one"), [None])
        self.assertEqual(resolve_case_indices(cases, [{"id": "A", "case_index": 1,
                         "case_sha256": case_fingerprint(cases[3])}], "one"), [3])
        self.assertFalse(matches_case_fingerprint({"case_sha256": "0" * 64}, cases[1]))
        self.assertFalse(matches_case_fingerprint({"case_sha256": case_fingerprint(cases[1])}, cases[3]))

    def test_inventory_get_path_preserves_escaped_alternatives(self):
        self.assertEqual(inventory_get_path(
            r"| VLLM-020 | vllm | GET `/server_info?config_format=json\|text` | response |"),
            "/server_info?config_format=json|text")
        self.assertIsNone(inventory_get_path("| X-001 | backend | POST `/test` | response |"))
        declared = "/server_info?config_format=json|text"
        self.assertTrue(matches_inventory_path("/server_info?config_format=json", declared))
        self.assertTrue(matches_inventory_path("/server_info?config_format=text", declared))
        self.assertFalse(matches_inventory_path("/server_info?config_format=other", declared))
        self.assertTrue(matches_inventory_path("/health?verbose=1", "/health"))
        self.assertTrue(matches_inventory_path("/v1/health", "/health|/v1/health"))
        self.assertFalse(matches_inventory_path("/healthz", "/health"))

    def test_vllm_server_info_inventory_matches_only_declared_formats(self):
        inventory = pathlib.Path(__file__).resolve().parent.parent / "docs/BACKEND_WEB_API_COVERAGE.md"
        line = next(line for line in inventory.read_text(encoding="utf-8-sig").splitlines()
                    if line.startswith("| VLLM-020 |"))
        route = inventory_get_path(line)
        self.assertTrue(matches_inventory_path("/server_info?config_format=json", route))
        self.assertTrue(matches_inventory_path("/server_info?config_format=text", route))
        self.assertFalse(matches_inventory_path("/server_info?config_format=other", route))

    def test_vllm_abort_response(self):
        self.assertTrue(valid_vllm_abort_response({"status": "aborted", "aborted": 0}))
        for value in ({"status": "ok", "aborted": 1}, {"status": "aborted", "aborted": True},
                      {"status": "aborted", "aborted": -1}, None):
            self.assertFalse(valid_vllm_abort_response(value))

    def test_backend_selection_requires_a_non_seed_case(self):
        cases = [{"id": "A", "seed": True, "dll_request": {"backend": "koboldcpp"}},
                 {"id": "B", "dll_request": {"backend": "ollama"}}]
        self.assertFalse(has_backend_cases(cases, "koboldcpp"))
        self.assertTrue(has_backend_cases(cases, "ollama"))
        self.assertTrue(has_backend_cases([{"id": "C", "command": ["models", "list"]}], "ollama"))

    def test_audit_rejects_changed_probe_and_strict_mode_rejects_legacy(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            case = {"id": "VLLM-043", "dll_request": {"backend": "vllm", "operation": "systemone"}}
            result = {"id": case["id"], "case_index": 0, "valid": True, "case_sha256": case_fingerprint(case)}
            evidence = root / "vllm-dll-systemone-operations.json"
            script = pathlib.Path(__file__).with_name("audit-live-evidence.py")
            # Use the real inventory and configured group to exercise the audit entry point.
            groups = json.loads(pathlib.Path(__file__).with_name("live-operation-cases.json").read_text(encoding="utf-8-sig"))
            actual = groups["dll-live-systemone"][1]
            result.update(id=actual["id"], case_index=1, case_sha256=case_fingerprint(actual))
            evidence.write_text(json.dumps({"backend": "vllm", "results": [result]}), encoding="utf-8")
            # A partial directory still reports missing groups, so inspect the specific diagnostic.
            def run(*options):
                return subprocess.run([sys.executable, str(script), str(root), *options],
                                      capture_output=True, text=True, check=False).stdout
            self.assertNotIn("probe definition changed", run())
            result["case_sha256"] = "0" * 64
            evidence.write_text(json.dumps({"backend": "vllm", "results": [result]}), encoding="utf-8")
            self.assertTrue("probe definition changed" in run() or "unmatched probe fingerprint" in run())
            del result["case_sha256"]
            evidence.write_text(json.dumps({"backend": "vllm", "results": [result]}), encoding="utf-8")
            self.assertIn("unbound historical result", run("--require-fingerprints"))

    def test_fingerprint_detects_changed_values_and_order(self):
        case = {"id": "A", "body": {"questions": {"z": 1, "a": 2}}}
        result = {"case_sha256": case_fingerprint(case)}
        self.assertTrue(matches_case_fingerprint(result, case))
        self.assertFalse(matches_case_fingerprint(result, {"id": "A", "body": {"questions": {"a": 2, "z": 1}}}))
        self.assertFalse(matches_case_fingerprint(result, {"id": "A", "body": {"questions": {"z": 3, "a": 2}}}))
        self.assertTrue(matches_case_fingerprint({"id": "A"}, case))

    def test_failed_result_requires_matching_successful_replacement(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            replacement = root / "ollama-current-operations.json"
            cases = [{"id": "OLL-032", "check": "json"}]
            groups = {"ollama-current": cases}
            result = {"id": "OLL-032", "valid": True, "check": "json", "case_index": 0,
                      "case_sha256": case_fingerprint(cases[0])}
            replacement.write_text(json.dumps({"results": [
                result
            ]}), encoding="utf-8")
            self.assertTrue(superseded_result(root, "ollama", {"id": "OLL-032"}, groups))
            self.assertFalse(superseded_result(root, "ollama", {"id": "OLL-036"}, groups))
            cases[0]["check"] = "empty"
            self.assertFalse(superseded_result(root, "ollama", {"id": "OLL-032"}, groups))
            cases[0]["check"] = "json"
            replacement.write_text(json.dumps({"results": [
                {**result, "check": "empty"}
            ]}), encoding="utf-8")
            self.assertFalse(superseded_result(root, "ollama", {"id": "OLL-032"}, groups))

    def test_named_and_prefixed_groups(self):
        groups = {"dll-live-lms-download": [], "vllm-dll-responses": []}
        self.assertEqual(dll_group("lm-studio-dll-download", "lm-studio", [], groups), "dll-live-lms-download")
        self.assertEqual(dll_group("vllm-dll-responses", "vllm", [], groups), "vllm-dll-responses")

    def test_fallback_requires_unique_ordered_match(self):
        cases = [{"id": "A", "dll_request": {"backend": "ollama"}},
                 {"id": "B", "dll_request": {"backend": "ollama"}}]
        groups = {"dll-live-one": cases}
        results = [{"id": "A"}, {"id": "B"}]
        self.assertEqual(dll_group("ollama-dll-old", "ollama", results, groups), "dll-live-one")
        self.assertIsNone(dll_group("ollama-dll-old", "ollama", results[::-1], groups))
        groups["dll-live-two"] = cases
        self.assertIsNone(dll_group("ollama-dll-old", "ollama", results, groups))


class NaturalDuplexTests(unittest.TestCase):
    def test_natural_probe_requires_current_check_version(self):
        case = {"check": "dll_vllm_duplex_natural"}
        for version in (None, 1, True):
            with self.assertRaises(ValueError):
                validate_check_version({**case, "check_version": version})
        validate_check_version({**case, "check_version": 2})

    def test_only_explicit_optional_timeouts_are_pending(self):
        self.assertTrue(pending_optional_timeout({"optional_environment": True}, {"valid": False, "timed_out": True}))
        self.assertFalse(pending_optional_timeout({}, {"valid": False, "timed_out": True}))
        self.assertFalse(pending_optional_timeout({"optional_environment": True}, {"valid": False}))
        self.assertFalse(pending_optional_timeout({"optional_environment": True}, {"valid": True, "timed_out": True}))

    def test_requires_completed_audio_before_close(self):
        events = [{"type": "session.created", "session": {"id": "s", "capabilities": {}}},
                  {"type": "response.created", "server_event_seq": 1},
                  {"type": "response.audio.delta", "server_event_seq": 2, "delta": "YQ=="},
                  {"type": "response.done", "server_event_seq": 3, "response": {"status": "completed"}},
                  {"type": "session.closed", "server_event_seq": 4}]
        self.assertTrue(valid_duplex_natural(events))
        for field in ("delta", "data"):
            audio = {"type": "response.output_audio.delta", "server_event_seq": 2, field: "YQ=="}
            self.assertTrue(valid_duplex_natural([*events[:2], audio, *events[3:]]))
        self.assertFalse(valid_duplex_natural([*events[:2], {"type": "response.output_audio.delta", "server_event_seq": 2, "audio": "YQ=="}, *events[3:]]))
        self.assertTrue(valid_duplex_natural([*events[:2], {"type": "response.output_audio.delta", "server_event_seq": 2, "delta": None, "data": "YQ=="}, *events[3:]]))
        self.assertTrue(valid_duplex_natural([*events[:2], {"type": "response.audio.delta", "server_event_seq": 2, "audio": "YQ=="}, *events[3:]]))
        for audio in ("invalid", "", None, 123):
            self.assertFalse(valid_duplex_natural([*events[:2], {"type": "response.audio.delta", "server_event_seq": 2, "delta": audio}, *events[3:]]))
        self.assertFalse(valid_duplex_natural([{**events[0], "session": {}}, *events[1:]]))
        self.assertFalse(valid_duplex_natural([*events[:2], {**events[2], "server_event_seq": 1}, *events[3:]]))
        self.assertFalse(valid_duplex_natural([*events[:2], {**events[2], "server_event_seq": True}, *events[3:]]))
        self.assertFalse(valid_duplex_natural([events[0], events[2], events[1], *events[3:]]))
        self.assertFalse(valid_duplex_natural([*events[:4], events[3], events[4]]))
        for status in ("cancelled", "failed", "in_progress", None):
            changed = [*events[:3], {**events[3], "response": {"status": status}}, events[-1]]
            self.assertFalse(valid_duplex_natural(changed))
        self.assertFalse(valid_duplex_natural(events[:2] + events[3:]))
        self.assertFalse(valid_duplex_natural(events[::-1]))
        self.assertFalse(valid_duplex_natural(events[:-1] + [{"type": "error"}, events[-1]]))


if __name__ == "__main__":
    unittest.main()
