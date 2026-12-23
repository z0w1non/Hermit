[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
# Install into a separate target so the vLLM environment keeps its CUDA ABI.
& wsl.exe -d Hermit-vLLM -u root -- /opt/hermit-omni/bootstrap/bin/uv pip install --python /opt/hermit-venv/bin/python --target /opt/hermit-live-profiles/nixl --no-deps 'nixl==1.6.0' 'nixl-cu13==1.6.0'
if ($LASTEXITCODE) { throw 'NIXL profile installation failed.' }
& wsl.exe -d Hermit-vLLM -u root -- env PYTHONPATH=/opt/hermit-live-profiles/nixl /opt/hermit-venv/bin/python -c 'import nixl'
if ($LASTEXITCODE) { throw 'NIXL profile import failed.' }
