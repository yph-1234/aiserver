#!/usr/bin/env bash
set -euo pipefail

read -r -s -p 'MySQL chatuser 密码: ' AISERVER_DB_PASSWORD
printf '\n'
if [[ -z "$AISERVER_DB_PASSWORD" ]]; then
    printf '密码不能为空。\n' >&2
    exit 1
fi
export AISERVER_DB_PASSWORD

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR/build-release"

if [[ ! -x ./http_server ]]; then
    printf '找不到 build-release/http_server，请先编译项目。\n' >&2
    exit 1
fi

if (($# == 0)); then
    set -- -p 8080
fi

exec ./http_server "$@"
