"""Regression tests for historical DLL evidence group resolution."""
import unittest
import json
import pathlib
import tempfile
import subprocess
import sys
from live_evidence_groups import case_fingerprint, dll_group, has_backend_cases, inventory_get_path, matches_case_fingerprint, matches_inventory_path, superseded_result, valid_vllm_abort_response


class EvidenceGroupTests(unittest.TestCase):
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
            self.assertIn("probe definition changed", run())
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


if __name__ == "__main__":
    unittest.main()
