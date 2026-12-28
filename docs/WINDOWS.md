# ScholarTrace on Native Windows 10/11 (64-bit, No WSL Required)

ScholarTrace builds and runs natively on Windows 10/11 using a native Win32 OS abstraction layer (`include/st_platform.h`: Win32 `SRWLOCK`, `_beginthreadex`, `CreateProcessA` with `CREATE_NO_WINDOW`, `Winsock2`, and `GetTempFileNameA`). No WSL, Linux VM, or MSYS2 POSIX runtime DLL is required to run `scholartrace.exe`.

## First-Time Setup

### Option A — Pre-Built Release ZIP (Fastest)
1. Download `ScholarTrace-Windows-x64.zip` from **GitHub Releases** (or GitHub Actions artifacts) and extract it (for example to `C:\ScholarTrace`).
2. *(Optional, recommended for dense semantic embeddings)* Install [Python 3.11+](https://www.python.org/downloads/windows/) (check **Add Python to PATH**) and double-click `setup-windows.bat` to configure `.semantic-venv` (`fastembed` with `BAAI/bge-small-en-v1.5` + `pypdf` PDF fallback).
3. Double-click `launch.bat` to start ScholarTrace in a standalone Microsoft Edge or Chrome desktop window.

### Option B — Build From Source
1. Install a C17 compiler: either [MSYS2](https://www.msys2.org/) UCRT64 (`pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-poppler make`) or Zig (`winget install zig.zig`), plus Python 3.10+.
2. Clone the repository and double-click `setup-windows.bat`. It compiles `scholartrace.exe`, verifies Windows built-in `curl.exe`, checks Poppler `pdftotext.exe` / installs `pypdf` fallback, sets up `.semantic-venv`, and preserves any existing `data\scholartrace.db`.
3. Double-click `launch.bat` to start the desktop GUI.

## Launcher Options & Transferred Ubuntu Database

- `launch.bat` — Starts `scholartrace.exe` on `127.0.0.1:8080` (auto-selecting a free port if `8080` is occupied) and opens Edge/Chrome in standalone `--app` mode.
- `launch.bat "C:\path\to\scholartrace.db"` — Launches directly against an existing transferred SQLite database (prints the DB path and loaded paper count; never silently creates an empty DB if the specified path does not exist).
- `launch.bat --backend-only` / `launch.bat --status` / `launch.bat --stop` — Manage the background server cleanly.

To transfer your existing Ubuntu corpus:
1. Run `./launch.sh --stop` on Ubuntu (flushes SQLite WAL cleanly into `data/scholartrace.db`).
2. Copy `data/scholartrace.db` into `data\` on Windows (optionally also copy `data/embedding_cache.db` for instant warm semantic embeddings).
3. Double-click `launch.bat`. Existing databases are never overwritten, and pending migrations automatically save a timestamped `.pre_migration_*.bak` backup first.
