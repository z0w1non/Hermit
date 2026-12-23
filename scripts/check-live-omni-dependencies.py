"""Report installed versions against the active Omni distribution requirements."""
from importlib import metadata

from packaging.requirements import Requirement

for item in metadata.requires("vllm-omni") or ():
    requirement = Requirement(item)
    if requirement.marker and not requirement.marker.evaluate({"extra": ""}):
        continue
    try:
        version = metadata.version(requirement.name)
    except metadata.PackageNotFoundError:
        version = None
    if version is None or version not in requirement.specifier:
        print(f"{requirement.name}{requirement.specifier}  installed={version or 'missing'}")
