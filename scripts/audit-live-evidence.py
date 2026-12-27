"""Audit recorded live results against every configured probe, including repeated IDs."""
import argparse
import json
import pathlib
import re
from live_evidence_groups import dll_group, expected_probe_check, matches_case_fingerprint, pending_optional_timeout, resolve_case_indices, superseded_result
from ollama_dll_fixture_cases import ACCOUNT_CASES, PROXY_CASES, LOCAL_CLOUD_CASES, LOCAL_WEB_CASES, fixture_definition
from comfy_agent_probe_cases import agent_dll_cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("evidence", type=pathlib.Path)
    parser.add_argument("--require-fingerprints", action="store_true",
                        help="Reject historical records without a probe definition fingerprint")
    args = parser.parse_args()
    groups = json.loads(pathlib.Path(__file__).with_name("live-operation-cases.json").read_text(encoding="utf-8-sig"))
    aliases = {"vllm-omni-audio-native": "vllm-omni-audio",
               "vllm-omni-video-trained-dll": "dll-live-vllm-omni-video-lifecycle",
               "vllm-omni-segment-native": "vllm-omni-segment",
               "vllm-fault-router-fixture": "vllm-fault",
               "vllm-omni-edit-trained": "vllm-omni-edit",
               "vllm-omni-haru-native": "vllm-omni-haru",
               "vllm-omni-video-trained": "vllm-omni-video",
               }
    for group in ("koboldcpp-batch-unavailable", "koboldcpp-utilities"):
        aliases[group + "-v1.127.1"] = group
    covered = set()
    pending_attempts = set()
    successful_attempts = set()
    problems = []
    unbound = 0
    inventory = pathlib.Path(__file__).resolve().parent.parent / "docs/BACKEND_WEB_API_COVERAGE.md"
    ids = {match.group(1) for line in inventory.read_text(encoding="utf-8-sig").splitlines()
           if (match := re.match(r"^\| ([A-Z]+-\d{3}) \|", line))}
    defined = {case["id"] for cases in groups.values() for case in cases if not case.get("seed")}
    defined.update(identifier for cases in groups.values() for case in cases if not case.get("seed")
                   for identifier in case.get("related_ids", []))
    retired = {"LCP-028", "LCP-046", "KC-040"}
    external_probes = {"OLL-008", "OLL-009", "OLL-022", "OLL-023"}
    for name in ("ollama-hosted-auth", "ollama-hosted-dll-auth", "ollama-hosted-fixture"):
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
        fixture_ids = {"ollama-dll-proxy": {"OLL-042", "OLL-043", "OLL-019", "OLL-026"},
                       "ollama-local-cloud-dll-fixture": {"OLL-042", "OLL-043"},
                       "ollama-dll-account-fixture": {"OLL-041", "OLL-046"},
                       "ollama-local-web-dll-fixture": {"OLL-009", "OLL-023"},
                       "ollama-hosted-dll-fixture": external_probes,
                       "comfyui-dll-bundle": {"CU-045"},
                       "comfyui-agent-dll-auth": {"CU-049", "CU-050"}}
        if name in fixture_ids:
            fixture_cases = (PROXY_CASES if name == "ollama-dll-proxy" else
                             ACCOUNT_CASES if name == "ollama-dll-account-fixture" else
                             LOCAL_CLOUD_CASES if name == "ollama-local-cloud-dll-fixture" else
                             LOCAL_WEB_CASES if name == "ollama-local-web-dll-fixture" else None)
            if name == "comfyui-agent-dll-auth":
                fixture_cases = [(case["id"],) for case in agent_dll_cases()]
            if fixture_cases is not None:
                for result in data["results"]:
                    index = result.get("case_index")
                    definition = (agent_dll_cases()[index] if name == "comfyui-agent-dll-auth"
                                  and type(index) is int and 0 <= index < len(fixture_cases) else None)
                    if name != "comfyui-agent-dll-auth" and type(index) is int and 0 <= index < len(fixture_cases):
                        definition = fixture_definition(*fixture_cases[index])
                    if (type(index) is not int or not 0 <= index < len(fixture_cases)
                            or not matches_case_fingerprint(result, definition)
                            or result["id"] != fixture_cases[index][0]):
                        problems.append((name, result["id"], "fixture definition mismatch"))
                    elif "case_sha256" not in result:
                        unbound += 1
                        if args.require_fingerprints:
                            problems.append((name, result["id"], "unbound historical result"))
            actual = {r["id"] for r in data["results"] if r.get("valid") and r.get("exit") == 0}
            if name != "comfyui-agent-dll-auth" and actual != fixture_ids[name]:
                problems.append((name, "fixture", "missing or failed result"))
            if name == "comfyui-agent-dll-auth" and (
                    {r["id"] for r in data["results"] if r.get("valid")
                     and r.get("exit") == (1 if r["id"] == "CU-049" else 0)} != fixture_ids[name]):
                problems.append((name, "fixture", "missing or failed rejection"))
            continue
        if group not in groups:
            continue
        cases = groups[group]
        results = data["results"]
        expected = [i for i, case in enumerate(cases) if not case.get("seed") and
                    (not group.startswith("dll-live-") or case["dll_request"]["backend"] == data["backend"])]
        indices = resolve_case_indices(cases, results, data["backend"] if group.startswith("dll-live-") else None)
        for position, result in enumerate(results):
            index = indices[position]
            if index is None and any(c.get("seed") and c["id"] == result["id"] for c in cases):
                continue
            if index is None and "case_sha256" in result:
                problems.append((name, result["id"], "unmatched probe fingerprint"))
                continue
            if index is None and any(c["id"] == result["id"] for c in cases):
                # Legacy duplicate results do not add coverage to an already matched case.
                continue
            if not isinstance(index, int) or index not in expected or cases[index]["id"] != result["id"]:
                problems.append((name, result["id"], "unmatched result"))
                continue
            covered.add((group, index, data["backend"] if group.startswith("dll-live-") else ""))
            if "case_sha256" not in result:
                unbound += 1
                if args.require_fingerprints:
                    problems.append((name, result["id"], "unbound historical result"))
            if not matches_case_fingerprint(result, cases[index]):
                problems.append((name, result["id"], "probe definition changed"))
            key = (group, index, data["backend"] if group.startswith("dll-live-") else "")
            if result.get("valid"):
                successful_attempts.add(key)
            if not result.get("valid"):
                if superseded_result(args.evidence, name, result, groups):
                    continue
                if pending_optional_timeout(cases[index], result):
                    pending_attempts.add(key)
                    continue
                problems.append((name, result["id"], "failed"))
            if result.get("command") is not None and result["command"] != cases[index].get("command"):
                problems.append((name, result["id"], "command mismatch"))
            expected_check = expected_probe_check(cases[index])
            derived_checks = {"dll_sd_extra": {"dll_png"}, "dll_tg_token_count": {"dll_generic"},
                              "dll_audio_format": {"dll_audio_format_mp3", "dll_audio_format_flac", "dll_audio_format_pcm", "dll_audio_format_opus"},
                              "dll_llama_generic": {"dll_generic"},
                              "dll_llama_tool_stream": {"dll_generic_stream_cancel"},
                              "dll_llama_router_events": {"dll_router_events"},
                              "dll_vllm_image_stream_single_stage": {"dll_image_stream_single_stage_rejection"}}
            if ("check" in result and result["check"] != expected_check
                    and result["check"] not in derived_checks.get(expected_check, set())):
                problems.append((name, result["id"], "check mismatch"))
    pending_environment = len(pending_attempts - successful_attempts)
    for group, cases in groups.items():
        if group in aliases:
            continue
        for index, case in enumerate(cases):
            if case.get("seed"):
                continue
            backend = case.get("dll_request", {}).get("backend", "") if group.startswith("dll-live-") else ""
            if (group, index, backend) not in covered:
                if case.get("optional_environment") is True:
                    pending_environment += 1
                    print(group, case["id"], "pending environment verification")
                else:
                    problems.append((group, case["id"], "missing result"))
    print(f"{len(covered)} recorded cases; {unbound} unbound results; {pending_environment} environment pending; {len(problems)} problems")
    for problem in problems:
        print(*problem)
    raise SystemExit(bool(problems))


if __name__ == "__main__":
    main()
