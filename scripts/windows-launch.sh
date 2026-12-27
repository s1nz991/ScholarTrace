#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
export PATH="/usr/bin:/ucrt64/bin:$PATH"
port="${SCHOLARTRACE_PORT:-8080}"
if ! [[ "$port" =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then
    echo "Invalid SCHOLARTRACE_PORT." >&2; exit 1
fi
url="http://127.0.0.1:$port"
[[ -x ./scholartrace.exe ]] || { echo "Run setup-windows.bat first." >&2; exit 1; }
for tool in curl pdftotext; do
    command -v "$tool" >/dev/null || { echo "Missing $tool. Run setup-windows.bat." >&2; exit 1; }
done
[[ -f web/index.html ]] || { echo "Missing compiled web interface." >&2; exit 1; }

# Parse known config keys as data, never execute an env file.
load_env() {
    local file="$1" line key value
    [[ -r "$file" ]] || return 0
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        [[ "$line" == *=* ]] || continue
        key="${line%%=*}"; value="${line#*=}"
        case "$key" in
            OPENALEX_API_KEY|SCHOLARTRACE_CONTACT_EMAIL|CROSSREF_MAILTO|UNPAYWALL_EMAIL|SEMANTIC_SCHOLAR_API_KEY|CORE_API_KEY|SCHOLARTRACE_DB|SCHOLARTRACE_PAPERS_DIR|SCHOLARTRACE_MAX_QUERIES|SCHOLARTRACE_MAX_CANDIDATES_PER_QUERY|SCHOLARTRACE_MAX_DOWNLOADS|SCHOLARTRACE_ONLINE_TIMEOUT_SEC|SCHOLARTRACE_MAX_DISK_MB|SCHOLARTRACE_REQUEST_TIMEOUT_SEC|SCHOLARTRACE_MAX_PDF_MB)
                if [[ "$value" == \"*\" || "$value" == \'*\' ]]; then value="${value:1:${#value}-2}"; fi
                if [[ -z "${!key:-}" && -n "$value" ]]; then export "$key=$value"; fi ;;
        esac
    done < "$file"
}
load_env .env
mkdir -p .windows-runtime
# Optional database path from launch.bat, or environment. Never silently create
# a new DB when the caller explicitly points to an existing corpus.
db_input="${1:-${SCHOLARTRACE_DB:-}}"
if [[ -n "$db_input" ]]; then
    db_path="$(cygpath -ua "$db_input")"
    [[ -f "$db_path" ]] || { echo "Database not found: $db_input" >&2; exit 1; }
else
    db_path="$PWD/data/scholartrace.db"
    if [[ ! -f "$db_path" ]]; then
        echo "No existing database found at $(cygpath -w "$db_path")."
        echo "To use a transferred database, close this window and run launch.bat with its full path."
        read -r -p "Create an empty repository here instead? [y/N] " answer || exit 1
        [[ "$answer" == [yY] || "$answer" == [yY][eE][sS] ]] || exit 1
    fi
fi
if [[ -n "${SCHOLARTRACE_PAPERS_DIR:-}" ]]; then
    papers_dir="$(cygpath -ua "$SCHOLARTRACE_PAPERS_DIR")"
else
    papers_dir="$(dirname "$db_path")/papers"
fi
mkdir -p "$(dirname "$db_path")" "$papers_dir"
echo "Using database: $(cygpath -w "$db_path")"

# Do not attach to or terminate an unrelated process on the same port.
if (echo >/dev/tcp/127.0.0.1/"$port") 2>/dev/null; then
    echo "Port $port is already in use. Close the other server or choose SCHOLARTRACE_PORT." >&2
    exit 1
fi

# Locate a Windows browser. Paths are converted explicitly for the native app.
browser=""
if [[ -n "${SCHOLARTRACE_BROWSER:-}" ]]; then
    browser="$(cygpath -u "$SCHOLARTRACE_BROWSER")"
fi
if [[ -z "$browser" ]]; then
    for candidate in "/c/Program Files (x86)/Microsoft/Edge/Application/msedge.exe" \
                     "/c/Program Files/Microsoft/Edge/Application/msedge.exe" \
                     "/c/Program Files/Google/Chrome/Application/chrome.exe" \
                     "/c/Program Files (x86)/Google/Chrome/Application/chrome.exe" \
                     "$(cygpath -u "${LOCALAPPDATA:-C:\\Users\\Default\\AppData\\Local}")/Google/Chrome/Application/chrome.exe"; do
        if [[ -x "$candidate" ]]; then browser="$candidate"; break; fi
    done
fi
[[ -x "$browser" ]] || { echo "Install Microsoft Edge or Google Chrome, or set SCHOLARTRACE_BROWSER to its exe path." >&2; exit 1; }

# Keep the server life cycle in this console. TERM invokes ScholarTrace's graceful shutdown.
./scholartrace.exe serve --port "$port" --db "$db_path" --papers-dir "$papers_dir" --web web >.windows-runtime/backend.log 2>&1 &
server_pid=$!
cleanup() {
    trap - EXIT INT TERM
    if kill -0 "$server_pid" 2>/dev/null; then
        echo "Stopping ScholarTrace safely..."
        kill -TERM "$server_pid" 2>/dev/null || true
        wait "$server_pid" || true
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
healthy=0
for ((attempt=0; attempt<90; attempt++)); do
    kill -0 "$server_pid" 2>/dev/null || break
    if body="$(curl --noproxy '*' -fsS --max-time 1 "$url/api/health" 2>/dev/null)" &&
       [[ "$body" == *'"status":"ok"'* && "$body" == *'"service":"ScholarTrace"'* ]]; then
        healthy=1; break
    fi
    sleep 1
done
if (( ! healthy )); then
    echo "Backend failed to start. See .windows-runtime/backend.log" >&2
    tail -n 20 .windows-runtime/backend.log >&2
    exit 1
fi
if [[ "$body" =~ \"indexed_papers\":([0-9]+) ]]; then
    indexed="${BASH_REMATCH[1]}"
    echo "Indexed papers loaded: $indexed"
    if (( indexed < 10 )); then
        echo "Warning: very small corpus. If you copied an existing database, check the path above."
    fi
fi
profile="$(cygpath -w "$(pwd)/.windows-runtime/browser-profile")"
MSYS2_ARG_CONV_EXCL='*' "$browser" "--app=$url" "--user-data-dir=$profile" --no-first-run &
echo "ScholarTrace is running at $url"
echo "Keep this console open while using the GUI. Press Enter to shut down safely."
read -r _ || true
