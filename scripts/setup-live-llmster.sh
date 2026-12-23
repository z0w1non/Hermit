#!/usr/bin/env bash
set -euo pipefail
archive=${1:?archive required}
model=${2:?model required}
DEBIAN_FRONTEND=noninteractive apt-get install --no-install-recommends -y -qq libgomp1 libatomic1
if ! test -x /root/.lmstudio/bin/lms; then
    mkdir -p /opt/hermit-llmster
    tar -xzf "$archive" -C /opt/hermit-llmster
    LMS_BOOTSTRAP_INSTALL_SH=1 /opt/hermit-llmster/llmster bootstrap
fi
/root/.lmstudio/bin/lms daemon up
if ! /root/.lmstudio/bin/lms ls --json | grep -q 'hermit/gemma/'; then
    /root/.lmstudio/bin/lms import "$model" --user-repo hermit/gemma --copy --yes
fi
