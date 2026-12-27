"""Regression tests for the live evidence gap report."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location(
    "gap_report", pathlib.Path(__file__).with_name("report-live-operation-gaps.py"))
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


class GapReportTests(unittest.TestCase):
    def test_permanently_unsupported_contract_is_verified_separately(self):
        self.assertEqual(report.classify([
            {"status": "passed", "kind": "expected_error", "environment": "local_server",
             "expected_behavior": "permanently_unsupported"},
        ]), "verified_unsupported")

    def test_fixture_and_expected_errors_do_not_count_as_local_success(self):
        self.assertEqual(report.classify([
            {"status": "passed", "kind": "expected_error", "environment": "local_server"},
            {"status": "passed", "kind": "hermit_operation", "environment": "loopback_fixture"},
        ]), "conditional_success")

    def test_local_success_requires_a_passed_non_error(self):
        self.assertEqual(report.classify([
            {"status": "failed", "kind": "hermit_operation", "environment": "local_server"},
            {"status": "passed", "kind": "expected_error", "environment": "local_server"},
        ]), "expected_error_only")
        self.assertEqual(report.classify([
            {"status": "passed", "kind": "hermit_operation", "environment": "local_server"},
        ]), "local_success")
        self.assertEqual(report.classify([]), "no_success")

    def test_transport_is_not_an_operation_success(self):
        self.assertEqual(report.classify([
            {"status": "passed", "kind": "hermit_transport", "environment": "local_server"},
            {"status": "passed", "kind": "dll_transport", "environment": "local_server"},
            {"status": "passed", "kind": "read_only_transport", "environment": "local_server"},
        ]), "no_success")

    def test_dll_evidence_is_independent_of_cli_and_transport(self):
        cli = {"status": "passed", "kind": "hermit_operation", "environment": "local_server"}
        transport = {"status": "passed", "kind": "dll_transport", "environment": "local_server"}
        fixture = {"status": "passed", "kind": "dll_operation", "environment": "loopback_fixture"}
        live = {"status": "passed", "kind": "dll_operation", "environment": "local_server"}
        self.assertEqual(report.classify_dll([cli, transport]), "no_success")
        self.assertEqual(report.classify_dll([cli, fixture]), "conditional_success")
        self.assertEqual(report.classify_dll([fixture, live]), "local_success")
        self.assertEqual(report.classify_dll([{**live, "status": "failed"}]), "no_success")

    def test_dll_rejection_does_not_count_as_operation_success(self):
        self.assertEqual(report.classify_dll([
            {"status": "passed", "kind": "dll_operation", "environment": "local_server"},
            {"status": "passed", "kind": "expected_error", "environment": "local_server",
             "expected_behavior": "permanently_unsupported"},
        ]), "verified_unsupported")
        self.assertEqual(report.classify_dll([
            {"status": "passed", "kind": "expected_error", "backend": "comfyui-dll-auth"},
        ]), "expected_error_only")


if __name__ == "__main__":
    unittest.main()
