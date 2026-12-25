"""Audit recorded live results against every configured probe, including repeated IDs."""
import argparse
import difflib
import json
import pathlib
import re
from live_evidence_groups import dll_group


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("evidence", type=pathlib.Path)
    args = parser.parse_args()
    groups = json.loads(pathlib.Path(__file__).with_name("live-operation-cases.json").read_text(encoding="utf-8-sig"))
    aliases = {"vllm-omni-audio-native": "vllm-omni-audio",
               "vllm-omni-segment-native": "vllm-omni-segment",
               "vllm-fault-router-fixture": "vllm-fault",
               "vllm-omni-edit-trained": "vllm-omni-edit",
               "vllm-omni-haru-native": "vllm-omni-haru",
               "vllm-omni-video-trained": "vllm-omni-video",
               }
    for group in ("koboldcpp-batch-unavailable", "koboldcpp-utilities"):
        aliases[group + "-v1.127.1"] = group
    covered = set()
    problems = []
    inventory = pathlib.Path(__file__).resolve().parent.parent / "docs/BACKEND_WEB_API_COVERAGE.md"
    ids = {match.group(1) for line in inventory.read_text(encoding="utf-8-sig").splitlines()
           if (match := re.match(r"^\| ([A-Z]+-\d{3}) \|", line))}
    defined = {case["id"] for cases in groups.values() for case in cases if not case.get("seed")}
    retired = {"LCP-028", "LCP-046", "KC-040"}
    external_probes = {"OLL-008", "OLL-009", "OLL-022", "OLL-023"}
    for name in ("ollama-hosted-auth", "ollama-hosted-fixture"):
        file = args.evidence / (name + "-operations.json")
        results = json.loads(file.read_text(encoding="utf-8-sig"))["results"] if file.exists() else []
        for identifier in sorted(external_probes - {r["id"] for r in results if r.get("valid")}):
            problems.append((name, identifier, "missing successful probe"))
    for identifier in sorted(ids - defined - retired - external_probes):
        problems.append(("inventory", identifier, "missing probe"))
    for identifier in sorted(defined - ids):
        problems.append(("inventory", identifier, "unknown probe"))
    for file in sorted(args.evidence.glob("*-operations.json")):
        name = file.name.removesuffix("-operations.json")
        data = json.loads(file.read_text(encoding="utf-8-sig"))
        group = ("dll-live-models" if name.endswith("-dll-models") else
                 "dll-live-chat" if name.endswith("-dll-chat") else
                 aliases.get(name, name))
        group = dll_group(name, data["backend"], data["results"], groups) or group
        fixture_ids = {"ollama-dll-proxy": {"OLL-042", "OLL-043"},
                       "ollama-local-web-dll-fixture": {"OLL-009", "OLL-023"},
                       "ollama-hosted-dll-fixture": external_probes,
                       "comfyui-dll-bundle": {"CU-045"}}
        if name in fixture_ids:
            actual = {r["id"] for r in data["results"] if r.get("valid") and r.get("exit") == 0}
            if actual != fixture_ids[name]:
                problems.append((name, "fixture", "missing or failed result"))
            continue
        if group not in groups:
            continue
        cases = groups[group]
        results = data["results"]
        expected = [i for i, case in enumerate(cases) if not case.get("seed") and
                    (not group.startswith("dll-live-") or case["dll_request"]["backend"] == name.split("-dll-")[0])]
        # Older records have no index. Match ordered subsequences without counting extra seeds.
        matcher = difflib.SequenceMatcher(None, [cases[i]["id"] for i in expected],
                                         [r["id"] for r in results], autojunk=False)
        legacy = {block.b + offset: expected[block.a + offset] for block in matcher.get_matching_blocks()
                  for offset in range(block.size)}
        for position, result in enumerate(results):
            index = result.get("case_index", legacy.get(position))
            if index is None and any(c.get("seed") and c["id"] == result["id"] for c in cases):
                continue
            if index is None and any(c["id"] == result["id"] for c in cases):
                # Legacy duplicate results do not add coverage to an already matched case.
                continue
            if isinstance(index, int) and (index not in expected or cases[index]["id"] != result["id"]):
                # Older runners numbered the cases after filtering by backend.
                if 0 <= index < len(expected) and cases[expected[index]]["id"] == result["id"]:
                    index = expected[index]
                else:
                    matches = [i for i in expected if cases[i]["id"] == result["id"]]
                    if len(matches) == 1:
                        index = matches[0]
            if not isinstance(index, int) or index not in expected or cases[index]["id"] != result["id"]:
                problems.append((name, result["id"], "unmatched result"))
                continue
            covered.add((group, index, name.split("-dll-")[0] if group.startswith("dll-live-") else ""))
            if not result.get("valid"):
                problems.append((name, result["id"], "failed"))
            if result.get("command") is not None and result["command"] != cases[index].get("command"):
                problems.append((name, result["id"], "command mismatch"))
            response_checks = {"dll_response_create", "sdk_transport_response_retrieve",
                               "sdk_transport_response_cancel", "sdk_transport_response_verify_cancel"}
            expected_check = cases[index].get("check", "json")
            derived_checks = {"dll_sd_extra": {"dll_png"}, "dll_tg_token_count": {"dll_generic"},
                              "dll_llama_generic": {"dll_generic"},
                              "dll_llama_tool_stream": {"dll_generic_stream_cancel"},
                              "dll_llama_router_events": {"dll_router_events"}}
            if ("check" in result and result["check"] not in response_checks
                    and result["check"] != expected_check
                    and result["check"] not in derived_checks.get(expected_check, set())):
                problems.append((name, result["id"], "check mismatch"))
    for group, cases in groups.items():
        if group in aliases:
            continue
        for index, case in enumerate(cases):
            if case.get("seed"):
                continue
            backend = case.get("dll_request", {}).get("backend", "") if group.startswith("dll-live-") else ""
            if (group, index, backend) not in covered:
                problems.append((group, case["id"], "missing result"))
    print(f"{len(covered)} recorded cases; {len(problems)} problems")
    for problem in problems:
        print(*problem)
    raise SystemExit(bool(problems))


if __name__ == "__main__":
    main()
