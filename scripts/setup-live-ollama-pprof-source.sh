#!/usr/bin/env bash
set -euo pipefail
runtime=${1:?runtime directory required}
work=/opt/hermit-live-ollama-pprof
mkdir -p "$work"
printf '%s  %s\n' \
  625e6b3f7170876645a980a9c5813c1bba8b3182ba2d06f002b8dcbb599b9f1f "$runtime/go1.26.12.linux-amd64.tar.gz" \
  d060ef97e19b98c300eafcee21f0b6468190a1393ca4313b0211145458679c12 "$runtime/ollama-f15458bf.tar.gz" | sha256sum --check
if [[ ! -x "$work/go/bin/go" ]]; then tar -xzf "$runtime/go1.26.12.linux-amd64.tar.gz" -C "$work"; fi
if [[ ! -f "$work/source/go.mod" ]]; then
  mkdir -p "$work/source"
  tar -xzf "$runtime/ollama-f15458bf.tar.gz" --strip-components=1 -C "$work/source"
fi
cat > "$work/source/hermit_live_pprof.go" <<'EOF'
package main

import _ "net/http/pprof"
EOF
export GOROOT="$work/go" PATH="$work/go/bin:$PATH" CGO_ENABLED=1
export GOPATH="$work/gopath" GOCACHE="$work/cache" GOTOOLCHAIN=local
mkdir -p "$work/lib"
ln -sf /usr/lib/x86_64-linux-gnu/libstdc++.so.6 "$work/lib/libstdc++.so"
export CGO_LDFLAGS="-L$work/lib"
cd "$work/source"
go build -o "$work/ollama-pprof" .
