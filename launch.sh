#!/usr/bin/env bash
# ScholarTrace Desktop Launcher for Ubuntu / KDE
# Launches the existing ISO C17 backend and displays the preserved web UI
# in a standalone Chrome/Chromium application window with safe lifecycle management.

set -euo pipefail

SCRIPT_PATH="$(readlink -f "${BASH_SOURCE[0]}")"
APP_DIR="$(dirname "$SCRIPT_PATH")"

PORT="${SCHOLARTRACE_PORT:-8080}"
HOST="127.0.0.1"
APP_URL="http://${HOST}:${PORT}"
HEALTH_URL="${APP_URL}/api/health"
BACKEND_BIN="${APP_DIR}/scholartrace"
DB_PATH="${APP_DIR}/data/scholartrace.db"
WEB_DIR="${APP_DIR}/web"
DESKTOP_SRC="${APP_DIR}/ScholarTrace.desktop"

RUNTIME_DIR="${XDG_RUNTIME_DIR:-/tmp}/scholartrace"
CLIENTS_DIR="${RUNTIME_DIR}/clients"
LOCK_FILE="${RUNTIME_DIR}/backend.lock"
MANAGED_PID_FILE="${RUNTIME_DIR}/managed_backend.pid"
BACKEND_LOG="${RUNTIME_DIR}/backend.log"
PROFILE_DIR="${XDG_DATA_HOME:-${HOME}/.local/share}/scholartrace/browser-profile"

STARTUP_TIMEOUT_SEC="${SCHOLARTRACE_STARTUP_TIMEOUT_SEC:-90}"
SHUTDOWN_TIMEOUT_SEC="${SCHOLARTRACE_SHUTDOWN_TIMEOUT_SEC:-30}"

CLIENT_REGISTERED=0
CLEANUP_DONE=0

log() {
    printf '[ScholarTrace] %s\n' "$*" >&2
}

notify_user() {
    local title="$1"
    local body="$2"
    local urgency="${3:-normal}"
    if command -v notify-send >/dev/null 2>&1; then
        notify-send -u "$urgency" -i "${APP_DIR}/assets/scholartrace.svg" "$title" "$body" 2>/dev/null || true
    fi
}

show_error() {
    local msg="$1"
    log "ERROR: ${msg}"
    if [[ ! -t 2 ]]; then
        if command -v kdialog >/dev/null 2>&1; then
            kdialog --title "ScholarTrace" --error "$msg" 2>/dev/null || true
        elif command -v zenity >/dev/null 2>&1; then
            zenity --error --title="ScholarTrace" --text="$msg" 2>/dev/null || true
        else
            notify_user "ScholarTrace Error" "$msg" "critical"
        fi
    fi
}

# Safely parse KEY=VALUE env files without executing shell code or overriding existing env vars.
load_env_file() {
    local file="$1"
    [[ -f "$file" && -r "$file" ]] || return 0

    local line key val
    while IFS= read -r line || [[ -n "$line" ]]; do
        # Strip trailing CR if CRLF
        line="${line%$'\r'}"
        # Skip empty lines and comments
        [[ "$line" =~ ^[[:space:]]*$ ]] && continue
        [[ "$line" =~ ^[[:space:]]*# ]] && continue
        # Optional leading 'export '
        line="${line#export }"
        [[ "$line" == *"="* ]] || continue

        key="${line%%=*}"
        val="${line#*=}"

        # Trim whitespace around key
        key="${key#"${key%%[![:space:]]*}"}"
        key="${key%"${key##*[![:space:]]*}"}"

        # Validate POSIX environment variable name
        [[ "$key" =~ ^[A-Za-z_][A-Za-z0-9_]*$ ]] || continue

        # Strip optional surrounding single or double quotes from value
        if [[ "$val" =~ ^\"(.*)\"$ ]]; then
            val="${BASH_REMATCH[1]}"
        elif [[ "$val" =~ ^\'(.*)\'$ ]]; then
            val="${BASH_REMATCH[1]}"
        fi

        # Preserve already-set non-empty environment variables
        if [[ -z "${!key:-}" && -n "$val" ]]; then
            export "${key}=${val}"
        fi
    done < "$file"
}

load_secrets_securely() {
    # Precedence:
    # 1. Existing environment variables (already exported by shell or systemd environment.d)
    # 2. User-private config outside Git (~/.config/scholartrace/env)
    # 3. Git-ignored project-local .env file ($APP_DIR/.env)
    local user_env="${XDG_CONFIG_HOME:-${HOME}/.config}/scholartrace/env"
    load_env_file "$user_env"
    load_env_file "${APP_DIR}/.env"
}

is_scholartrace_pid() {
    local pid="$1"
    [[ -n "$pid" && "$pid" =~ ^[0-9]+$ ]] || return 1
    kill -0 "$pid" 2>/dev/null || return 1
    if [[ -r "/proc/${pid}/cmdline" ]]; then
        tr '\0' ' ' < "/proc/${pid}/cmdline" 2>/dev/null | grep -q 'scholartrace.*serve'
        return $?
    fi
    return 0
}

check_health() {
    local body
    body="$(curl -fsS --max-time 2 "$HEALTH_URL" 2>/dev/null)" || return 1
    [[ "$body" == *'"status":"ok"'* && "$body" == *'"service":"ScholarTrace"'* ]]
}

port_is_open() {
    (echo >/dev/tcp/"$HOST"/"$PORT") >/dev/null 2>&1
}

find_browser() {
    if [[ -n "${SCHOLARTRACE_BROWSER:-}" ]]; then
        if [[ -x "$SCHOLARTRACE_BROWSER" ]]; then
            printf '%s\n' "$SCHOLARTRACE_BROWSER"
            return 0
        fi
        local resolved
        resolved="$(command -v "$SCHOLARTRACE_BROWSER" 2>/dev/null || true)"
        if [[ -n "$resolved" ]]; then
            printf '%s\n' "$resolved"
            return 0
        fi
    fi

    local candidates=(
        "google-chrome"
        "google-chrome-stable"
        "/opt/google/chrome/chrome"
        "chromium"
        "chromium-browser"
        "/snap/bin/chromium"
        "/usr/bin/google-chrome"
        "/usr/bin/google-chrome-stable"
        "/usr/bin/chromium"
        "/usr/bin/chromium-browser"
    )

    local candidate path
    for candidate in "${candidates[@]}"; do
        if [[ "$candidate" == /* ]]; then
            if [[ -x "$candidate" ]]; then
                printf '%s\n' "$candidate"
                return 0
            fi
        else
            path="$(command -v "$candidate" 2>/dev/null || true)"
            if [[ -n "$path" && -x "$path" ]]; then
                printf '%s\n' "$path"
                return 0
            fi
        fi
    done

    return 1
}

install_desktop_entry() {
    local apps_dir="${XDG_DATA_HOME:-${HOME}/.local/share}/applications"
    local target="${apps_dir}/ScholarTrace.desktop"

    if [[ ! -f "$DESKTOP_SRC" ]]; then
        show_error "Desktop file not found at ${DESKTOP_SRC}."
        return 1
    fi

    mkdir -p "$apps_dir"
    cp "$DESKTOP_SRC" "$target"
    chmod +x "$target"

    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database "$apps_dir" 2>/dev/null || true
    fi
    if command -v kbuildsycoca6 >/dev/null 2>&1; then
        kbuildsycoca6 --noincremental 2>/dev/null || true
    elif command -v kbuildsycoca5 >/dev/null 2>&1; then
        kbuildsycoca5 --noincremental 2>/dev/null || true
    fi

    log "Installed desktop launcher to ${target}"
    log "ScholarTrace is now available in the Ubuntu/KDE application menu."
}

stop_managed_backend() {
    [[ -f "$MANAGED_PID_FILE" ]] || return 0
    local mpid
    mpid="$(cat "$MANAGED_PID_FILE" 2>/dev/null || true)"

    if ! is_scholartrace_pid "$mpid"; then
        rm -f "$MANAGED_PID_FILE"
        return 0
    fi

    log "Stopping ScholarTrace C17 backend (PID ${mpid}) gracefully..."
    # SIGTERM invokes st_bulk_importer_shutdown(), st_online_jobs_shutdown(),
    # mg_stop() (waits for active HTTP/DB requests), and st_repo_close() (SQLite WAL flush).
    kill -TERM "$mpid" 2>/dev/null || true

    local max_ticks=$(( SHUTDOWN_TIMEOUT_SEC * 5 ))
    local tick=0
    while kill -0 "$mpid" 2>/dev/null && (( tick < max_ticks )); do
        sleep 0.2
        (( tick += 1 ))
    done

    if kill -0 "$mpid" 2>/dev/null; then
        log "Backend still finalizing database transactions; waiting an extra 5 seconds..."
        local extra=0
        while kill -0 "$mpid" 2>/dev/null && (( extra < 25 )); do
            sleep 0.2
            (( extra += 1 ))
        done
    fi

    if kill -0 "$mpid" 2>/dev/null; then
        log "WARNING: Backend PID ${mpid} did not exit after graceful timeout; forcing termination."
        kill -KILL "$mpid" 2>/dev/null || true
    else
        log "Backend exited cleanly."
    fi

    rm -f "$MANAGED_PID_FILE"
}

cleanup() {
    if (( CLEANUP_DONE == 1 )); then
        return 0
    fi
    CLEANUP_DONE=1

    if (( CLIENT_REGISTERED == 1 )); then
        mkdir -p "$RUNTIME_DIR" "$CLIENTS_DIR" 2>/dev/null || true
        (
            flock -x 200
            rm -f "${CLIENTS_DIR}/$$"

            # Prune stale client markers from exited launcher processes
            local active_clients=0
            local f cid
            for f in "${CLIENTS_DIR}"/*; do
                [[ -e "$f" ]] || continue
                cid="$(basename "$f")"
                if [[ "$cid" =~ ^[0-9]+$ ]] && kill -0 "$cid" 2>/dev/null; then
                    (( active_clients += 1 ))
                else
                    rm -f "$f"
                fi
            done

            if (( active_clients == 0 )); then
                stop_managed_backend
            else
                log "Keeping backend running (${active_clients} other ScholarTrace session(s) active)."
            fi
        ) 200>"$LOCK_FILE"
    fi
}

ensure_backend_started() {
    local register_client="${1:-1}"

    if [[ ! -x "$BACKEND_BIN" ]]; then
        show_error "ScholarTrace backend binary not found or not executable at ${BACKEND_BIN}."
        return 1
    fi

    mkdir -p "$RUNTIME_DIR" "$CLIENTS_DIR"
    chmod 700 "$RUNTIME_DIR" 2>/dev/null || true

    local spawned_here=0
    local backend_pid=""

    {
        flock -x 200

        if (( register_client == 1 )); then
            printf '%s\n' "$$" > "${CLIENTS_DIR}/$$"
            CLIENT_REGISTERED=1
        fi

        if check_health; then
            log "Reusing already-running ScholarTrace backend on ${APP_URL}."
            if [[ -f "$MANAGED_PID_FILE" ]]; then
                backend_pid="$(cat "$MANAGED_PID_FILE" 2>/dev/null || true)"
            fi
        elif [[ -f "$MANAGED_PID_FILE" ]] && is_scholartrace_pid "$(cat "$MANAGED_PID_FILE" 2>/dev/null || true)"; then
            backend_pid="$(cat "$MANAGED_PID_FILE")"
            log "ScholarTrace backend (PID ${backend_pid}) is already starting; waiting for readiness..."
        elif port_is_open; then
            show_error "Port ${PORT} on ${HOST} is already in use by another application. Set SCHOLARTRACE_PORT to another port or stop the conflicting process."
            return 1
        else
            rm -f "$MANAGED_PID_FILE"
            log "Starting ScholarTrace C17 backend on ${APP_URL}..."
            notify_user "ScholarTrace" "Loading indexed research corpus and starting desktop application..." "low"

            (
                cd "$APP_DIR"
                nohup "$BACKEND_BIN" serve --port "$PORT" --db "$DB_PATH" --web "$WEB_DIR" \
                    >>"$BACKEND_LOG" 2>&1 </dev/null 200>&- &
                printf '%s\n' "$!" > "$MANAGED_PID_FILE"
            )

            backend_pid="$(cat "$MANAGED_PID_FILE")"
            spawned_here=1
            log "Backend started (PID ${backend_pid}); loading repository index..."
        fi
    } 200>"$LOCK_FILE"

    # Wait until /api/health reports ready
    local max_ticks=$(( STARTUP_TIMEOUT_SEC * 3 ))
    local tick=0
    while (( tick < max_ticks )); do
        if check_health; then
            log "Backend ready at ${APP_URL}."
            return 0
        fi

        if [[ -n "$backend_pid" ]] && ! kill -0 "$backend_pid" 2>/dev/null; then
            local tail_log
            tail_log="$(tail -n 15 "$BACKEND_LOG" 2>/dev/null || true)"
            show_error "ScholarTrace backend exited unexpectedly during startup. Log (${BACKEND_LOG}): ${tail_log}"
            return 1
        fi

        sleep 0.33
        (( tick += 1 ))
    done

    show_error "Timed out after ${STARTUP_TIMEOUT_SEC}s waiting for ScholarTrace backend at ${HEALTH_URL}. Check ${BACKEND_LOG}."
    return 1
}

main() {
    case "${1:-}" in
        --install-desktop)
            install_desktop_entry
            exit 0
            ;;
        --stop)
            mkdir -p "$RUNTIME_DIR" "$CLIENTS_DIR"
            (
                flock -x 200
                stop_managed_backend
            ) 200>"$LOCK_FILE"
            exit 0
            ;;
        --status)
            if check_health; then
                curl -fsS --max-time 2 "$HEALTH_URL"
                printf '\n'
                exit 0
            else
                log "ScholarTrace backend is not running on ${APP_URL}."
                exit 1
            fi
            ;;
        --backend-only)
            load_secrets_securely
            ensure_backend_started 0
            exit 0
            ;;
        -h|--help)
            cat <<EOF
Usage: $(basename "$0") [OPTION]

Launch ScholarTrace as a standalone desktop application.

Options:
  --install-desktop   Install ScholarTrace.desktop into ~/.local/share/applications
  --backend-only      Start (or reuse) the C17 backend and exit once ready
  --status            Check backend readiness and print /api/health JSON
  --stop              Gracefully stop the launcher-managed C17 backend
  -h, --help          Show this help message
EOF
            exit 0
            ;;
        "")
            ;;
        *)
            log "Unknown option: $1 (try --help)"
            exit 1
            ;;
    esac

    load_secrets_securely

    local browser_bin
    if ! browser_bin="$(find_browser)"; then
        show_error "Could not find Google Chrome or Chromium. Install Chrome/Chromium or set SCHOLARTRACE_BROWSER=/path/to/chrome."
        exit 1
    fi

    trap cleanup EXIT INT TERM HUP

    ensure_backend_started 1

    mkdir -p "$PROFILE_DIR"
    chmod 700 "$PROFILE_DIR" 2>/dev/null || true

    log "Opening ScholarTrace GUI using ${browser_bin}..."
    "$browser_bin" \
        --app="$APP_URL" \
        --user-data-dir="$PROFILE_DIR" \
        --class=ScholarTrace \
        --name=ScholarTrace \
        --new-window \
        --no-first-run \
        --no-default-browser-check \
        --disable-default-apps \
        --disable-sync \
        --window-size=1360,880 \
        >/dev/null 2>&1 || true

    log "ScholarTrace window closed."
}

main "$@"
