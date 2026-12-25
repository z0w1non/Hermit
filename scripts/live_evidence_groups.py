"""Resolve historical DLL evidence filenames to configured probe groups."""


def dll_group(name, backend, results, groups):
    if "-dll-" not in name:
        return None
    suffix = name.split("-dll-", 1)[1]
    prefixes = {"comfyui": "comfy-", "koboldcpp": "kobold-", "lm-studio": "lms-",
                "text-generation-webui": "tg-", "style-bert-vits2": "style-"}
    for candidate in (name, "dll-live-" + suffix, "dll-live-" + prefixes.get(backend, "") + suffix):
        if candidate in groups:
            return candidate
    observed = [result["id"] for result in results]
    candidates = []
    for key, cases in groups.items():
        if key.startswith("dll-live-"):
            selected = [case["id"] for case in cases if case.get("dll_request", {}).get("backend") == backend
                        and not case.get("seed")]
            if selected and selected == observed:
                candidates.append(key)
    return candidates[0] if len(candidates) == 1 else None
