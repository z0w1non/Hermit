#!/usr/bin/env bash
set -euo pipefail
directory=/opt/hermit-live-profiles/oci-registry
mkdir -p "$directory"
if [[ ! -f "$directory/localhost.key" ]] || ! openssl x509 -checkend 3600 -noout -in "$directory/localhost.crt" >/dev/null 2>&1; then
    umask 077
    openssl req -x509 -newkey rsa:2048 -sha256 -nodes -days 365 -keyout "$directory/localhost.key" -out "$directory/localhost.crt" -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" -addext "basicConstraints=critical,CA:TRUE" >/dev/null 2>&1
fi
