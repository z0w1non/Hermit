"""Regression tests for historical DLL evidence group resolution."""
import unittest
from live_evidence_groups import dll_group


class EvidenceGroupTests(unittest.TestCase):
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
