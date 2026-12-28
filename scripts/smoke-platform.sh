#!/usr/bin/env bash
# Use a disposable repository, independent of the user's database.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
bin=./scholartrace
case "$(uname -s)" in MSYS*|MINGW*|CYGWIN*) bin=./scholartrace.exe;; esac
scratch="$(mktemp -d)"
pid=""
cleanup() {
    if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" || true; fi
    rm -rf "$scratch"
}
trap cleanup EXIT
printf '%s\n' 'Experimental zebrafish microscopy reveals distinct fluorescent patterns within developing neural tissues during controlled laboratory observation.' >"$scratch/reference.txt"
"$bin" add "$scratch/reference.txt" --title "Synthetic regression reference" --db "$scratch/test.db" --papers-dir "$scratch/papers"
port=18080
"$bin" serve --port "$port" --db "$scratch/test.db" --papers-dir "$scratch/papers" --web web >"$scratch/server.log" 2>&1 &
pid=$!
for ((i=0; i<30; i++)); do
    kill -0 "$pid" 2>/dev/null || { cat "$scratch/server.log"; exit 1; }
    if curl --noproxy '*' -fsS --max-time 1 "http://127.0.0.1:$port/api/health" >"$scratch/health.json" 2>/dev/null; then break; fi
    sleep 1
done
grep -q '"status":"ok"' "$scratch/health.json"
curl --noproxy '*' -fsS "http://127.0.0.1:$port/" >"$scratch/index.html"
grep -qi '<html' "$scratch/index.html"
curl --noproxy '*' -fsS -F "text=Experimental zebrafish microscopy reveals distinct fluorescent patterns within developing neural tissues during controlled laboratory observation." "http://127.0.0.1:$port/api/analyze" >"$scratch/report.json"
grep -q 'Synthetic regression reference' "$scratch/report.json"
echo "Server, GUI assets and source attribution smoke test passed."
