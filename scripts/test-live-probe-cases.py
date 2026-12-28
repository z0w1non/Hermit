"""Regression tests for configured live-probe case reporting."""
import importlib.util
import pathlib
import unittest

from live_evidence_groups import case_fingerprint, probe_case_status, validate_check_version

spec = importlib.util.spec_from_file_location(
    "probe_report", pathlib.Path(__file__).with_name("report-live-probe-cases.py"))
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


class ProbeCaseTests(unittest.TestCase):
    def test_versioned_checks_reject_stale_or_unknown_versions(self):
        case = {"id": "SB-010", "check": "dll_style_editor_synthesis", "check_version": 2}
        validate_check_version(case)
        for version in (None, 1, 3):
            old = {**case, "check_version": version}
            with self.assertRaises(ValueError):
                validate_check_version(old)
            self.assertNotEqual(case_fingerprint(case), case_fingerprint(old))

    def test_only_bound_matching_results_count(self):
        case = {"id": "TEST-001", "check": "first"}
        stale = {"valid": True, "case_sha256": case_fingerprint({**case, "check": "second"})}
        self.assertEqual(probe_case_status(case, [{"valid": True}, stale]), "unverified")
        passed = {"valid": True, "case_sha256": case_fingerprint(case)}
        failed = {**passed, "valid": False}
        self.assertEqual(probe_case_status(case, [failed]), "failed")
        self.assertEqual(probe_case_status(case, [failed, passed]), "failed")
        self.assertEqual(probe_case_status(case, [passed, failed]), "failed")
        self.assertEqual(probe_case_status(case, [passed]), "passed")

    def test_optional_timeout_is_pending(self):
        case = {"id": "TEST-001", "optional_environment": True}
        timeout = {"valid": False, "timed_out": True, "case_sha256": case_fingerprint(case)}
        self.assertEqual(probe_case_status(case, []), "pending")
        self.assertEqual(probe_case_status(case, [timeout]), "pending")
        passed = {"valid": True, "case_sha256": case_fingerprint(case)}
        self.assertEqual(probe_case_status(case, [timeout, passed]), "passed")
        self.assertEqual(probe_case_status(case, [{**timeout, "timed_out": False}]), "failed")

    def test_repeated_ids_are_distinct_cases(self):
        import json
        import tempfile
        first = {"id": "TEST-001", "check": "first"}
        second = {"id": "TEST-001", "check": "second"}
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory)
            (path / "sample-operations.json").write_text(json.dumps({
                "backend": "sample", "results": [{"id": "TEST-001", "case_index": 1,
                "valid": True, "case_sha256": case_fingerprint(second)}]}), encoding="utf-8")
            rows = report.collect_cases({"sample": [first, second]}, path)
        self.assertEqual([row[3] for row in rows], ["unverified", "passed"])

    def test_explicitly_superseded_failure_does_not_hide_replacement(self):
        import json
        import tempfile
        old = {"id": "OLL-032", "check": "json"}
        replacement = {"id": "OLL-032", "check": "json", "revision": 2}
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory)
            for name, case, valid in (("ollama", old, False), ("ollama-current", replacement, True)):
                (path / (name + "-operations.json")).write_text(json.dumps({
                    "backend": "ollama", "results": [{"id": case["id"], "case_index": 0,
                    "valid": valid, "check": "json", "case_sha256": case_fingerprint(case)}]}), encoding="utf-8")
            rows = report.collect_cases({"ollama": [old], "ollama-current": [replacement]}, path)
        # The old probe remains unverified; the replacement has its own pass.
        self.assertEqual([row[3] for row in rows], ["unverified", "passed"])


if __name__ == "__main__":
    unittest.main()
