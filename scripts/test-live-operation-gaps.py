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


if __name__ == "__main__":
    unittest.main()
