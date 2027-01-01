#!/bin/sh
set -eu
work=$(mktemp -d /tmp/yk.XXXXXXXX)
export YK_HOME="$work/service" YK_MOCK=1 YK_NO_SOURCE=1
export CODEX_HOME="$work"
python3 - <<'SQL'
import os,sqlite3
db=sqlite3.connect(os.environ["CODEX_HOME"]+"/state_5.sqlite")
db.execute("CREATE TABLE threads(id TEXT, name TEXT, title TEXT)")
db.executemany("INSERT INTO threads VALUES(?,?,?)",[("a","显示名称","提问内容"),("b"," ","标题"),("c","未请求","")])
db.commit()
SQL
cp build/YUANkeyboard.app/Contents/MacOS/yk-core "$work/"
trap '"$work/yk-core" ctl stop >/dev/null 2>&1 || true' EXIT
swiftc -Osize -parse-as-library ui/Client.swift ui/Login.swift tests/AppSmoke.swift -o "$work/client"
"$work/client"
"$work/yk-core" ctl status | grep -q '"preview":false'
echo 'Background survived client exit'
