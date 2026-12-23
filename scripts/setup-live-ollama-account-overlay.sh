#!/usr/bin/env bash
set -euo pipefail
work=/opt/hermit-live-ollama-pprof
export GOROOT="$work/go" PATH="$work/go/bin:$PATH" CGO_ENABLED=1
export GOPATH="$work/gopath" GOCACHE="$work/cache" GOTOOLCHAIN=local CGO_LDFLAGS="-L$work/lib"
python3 - "$work" <<'PY'
import json, pathlib, sys
work = pathlib.Path(sys.argv[1])
source = work / 'source/server/routes.go'
text = source.read_text()
start = text.index('func (s *Server) SignoutHandler(')
end = text.index('\nfunc ', start + 1)
section = text[start:end]
old = 'url.Parse("https://ollama.com")'
assert section.count(old) == 1
section = section.replace(old, 'url.Parse(os.Getenv("HERMIT_LIVE_ACCOUNT_URL"))')
overlay = work / 'account-routes.go'
overlay.write_text(text[:start] + section + text[end:])
(work / 'account-overlay.json').write_text(json.dumps({'Replace': {str(source): str(overlay)}}))
PY
cd "$work/source"
go build -overlay "$work/account-overlay.json" -o "$work/ollama-account-fixture" .
