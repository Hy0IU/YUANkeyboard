#!/bin/sh
set -eu
work=$(mktemp -d /tmp/yk.XXXXXXXX)
export YK_HOME="$work/service" YK_MOCK=1 YK_NO_SOURCE=1
cp build/YUANkeyboard.app/Contents/MacOS/yk-core "$work/"
trap '"$work/yk-core" ctl stop >/dev/null 2>&1 || true' EXIT
swiftc -Osize -parse-as-library ui/Client.swift tests/AppSmoke.swift -o "$work/client"
"$work/client"
"$work/yk-core" ctl status | grep -q '"preview":false'
echo 'Background survived client exit'
