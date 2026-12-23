#!/usr/bin/env bash
set -euo pipefail
wheel=${1:?uv wheel required}
sed -i 's|http://archive.ubuntu.com|https://archive.ubuntu.com|g; s|http://security.ubuntu.com|https://security.ubuntu.com|g' /etc/apt/sources.list.d/ubuntu.sources
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install --no-install-recommends -y -qq python3-venv python3-dev gcc libc6-dev curl ca-certificates
python3 -m venv /opt/hermit-venv
/opt/hermit-venv/bin/pip install --no-index "$wheel"
/opt/hermit-venv/bin/uv pip install --python /opt/hermit-venv/bin/python --index-url https://pypi.org/simple 'vllm[audio]==0.35.0' --torch-backend=auto
/opt/hermit-venv/bin/uv pip install --python /opt/hermit-venv/bin/python --index-url https://pypi.org/simple 'peft==0.22.0'
/opt/hermit-venv/bin/uv pip install --python /opt/hermit-venv/bin/python --index-url https://pypi.org/simple 'cohere==7.4.0'
