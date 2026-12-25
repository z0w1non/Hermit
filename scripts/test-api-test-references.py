"""Regression tests for named API test reference checking."""
import importlib.util
import pathlib
import unittest

spec = importlib.util.spec_from_file_location("references", pathlib.Path(__file__).with_name("check-api-test-references.py"))
references = importlib.util.module_from_spec(spec)
spec.loader.exec_module(references)


class ReferenceTests(unittest.TestCase):
    def test_missing_named_tests_are_reported(self):
        inventory = "| LCP-001 | ExceptionSafeMain.maps_good and ExceptionSafeMain.maps_missing | github.com |"
        found, missing = references.missing_references(inventory, {("ExceptionSafeMain", "maps_good")})
        self.assertEqual(len(found), 2)
        self.assertEqual(missing, [("LCP-001", "ExceptionSafeMain", "maps_missing")])


if __name__ == "__main__":
    unittest.main()
