@echo off
setlocal EnableExtensions EnableDelayedExpansion

REM ============================================================================
REM ScholarTrace — Native Windows 10/11 Setup Script (No WSL Required)
REM Checks dependencies, builds scholartrace.exe, sets up .semantic-venv
REM (FastEmbed BAAI/bge-small-en-v1.5 + pypdf fallback), and validates the app.
REM Never overwrites an existing data\scholartrace.db!
REM ============================================================================

cd /d "%~dp0"
set "APP_DIR=%~dp0"
if "%APP_DIR:~-1%"=="\" set "APP_DIR=%APP_DIR:~0,-1%"

echo ========================================================================
echo   ScholarTrace Native Windows Setup
echo   Directory: %APP_DIR%
echo ========================================================================
echo.

REM --- 1. Verify compiled frontend bundle ---
if not exist "web\index.html" (
    echo [ERROR] Compiled frontend bundle not found at web\index.html.
    echo         If you cloned without compiled assets, run:
    echo           npm --prefix frontend install ^&^& npm --prefix frontend run build
    pause
    exit /b 1
)
echo [OK] Compiled frontend bundle found (web\index.html).

REM --- 2. Verify Windows built-in curl.exe ---
where curl.exe >nul 2>&1
if errorlevel 1 (
    echo [WARN] curl.exe was not found on PATH. Online academic search requires curl.exe (built into Windows 10/11).
) else (
    echo [OK] curl.exe found.
)

REM --- 3. Locate or build scholartrace.exe ---
set "CC_CMD="
where gcc >nul 2>&1
if not errorlevel 1 set "CC_CMD=gcc"
if not defined CC_CMD if exist "C:\msys64\ucrt64\bin\gcc.exe" (
    set "PATH=C:\msys64\ucrt64\bin;%PATH%"
    set "CC_CMD=gcc"
)
if not defined CC_CMD if exist "C:\msys64\mingw64\bin\gcc.exe" (
    set "PATH=C:\msys64\mingw64\bin;%PATH%"
    set "CC_CMD=gcc"
)
if not defined CC_CMD if exist ".tools\zig\zig.exe" (
    set "CC_CMD=.tools\zig\zig.exe cc"
)
if not defined CC_CMD (
    where zig >nul 2>&1
    if not errorlevel 1 set "CC_CMD=zig cc"
)

if defined CC_CMD (
    echo [INFO] C17 compiler detected: %CC_CMD%
    echo [INFO] Building native scholartrace.exe ...
    if not exist "build" mkdir "build"

    set "CFLAGS_STRICT=-std=c17 -O2 -Wall -Wextra -Wpedantic -Iinclude -Ithird_party/sqlite -Ithird_party/cjson -Ithird_party/civetweb -Ithird_party/miniz"
    set "CFLAGS_3P=-O2 -w -Ithird_party/sqlite -Ithird_party/cjson -Ithird_party/civetweb -Ithird_party/miniz -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION=1 -DNO_SSL -DNO_CGI -DUSE_STACK_SIZE=102400"

    set "OBJS="
    for %%F in (tokenizer rolling_hash winnowing merge_sort intervals inverted_index passage_matcher lcs similarity analytics doc_parser http_client repository reference_extractor academic_search fulltext_retriever hybrid_engine online_analysis bulk_importer report http_server main) do (
        %CC_CMD% !CFLAGS_STRICT! -c "src\%%F.c" -o "build\%%F.o"
        if errorlevel 1 (
            echo [ERROR] Compilation failed on src\%%F.c
            pause
            exit /b 1
        )
        set "OBJS=!OBJS! build\%%F.o"
    )

    if not exist "build\sqlite3.o" (
        %CC_CMD% !CFLAGS_3P! -c "third_party\sqlite\sqlite3.c" -o "build\sqlite3.o" || goto :build_fail
    )
    if not exist "build\cJSON.o" (
        %CC_CMD% !CFLAGS_3P! -c "third_party\cjson\cJSON.c" -o "build\cJSON.o" || goto :build_fail
    )
    if not exist "build\civetweb.o" (
        %CC_CMD% !CFLAGS_3P! -c "third_party\civetweb\civetweb.c" -o "build\civetweb.o" || goto :build_fail
    )
    if not exist "build\miniz.o" (
        %CC_CMD% !CFLAGS_3P! -c "third_party\miniz\miniz.c" -o "build\miniz.o" || goto :build_fail
    )

    %CC_CMD% !OBJS! build\sqlite3.o build\cJSON.o build\civetweb.o build\miniz.o -static-libgcc -lws2_32 -ladvapi32 -lpsapi -lm -o scholartrace.exe
    if errorlevel 1 goto :build_fail
    echo [OK] Built scholartrace.exe successfully.
) else (
    if exist "scholartrace.exe" (
        echo [OK] Pre-built scholartrace.exe found (no local C compiler needed).
    ) else (
        echo [ERROR] No C17 compiler found and scholartrace.exe is not present.
        echo         Install MSYS2/MinGW-w64 GCC or Zig, or download the pre-built
        echo         ScholarTrace Windows Release ZIP from GitHub Releases.
        echo         Quick install via winget:
        echo           winget install zig.zig
        echo         Then re-run setup-windows.bat.
        pause
        exit /b 1
    )
)

REM --- 4. Check Poppler pdftotext ---
set "HAS_PDFTOTEXT=0"
where pdftotext.exe >nul 2>&1 && set "HAS_PDFTOTEXT=1"
if exist ".tools\poppler\Library\bin\pdftotext.exe" set "HAS_PDFTOTEXT=1"
if exist ".tools\poppler\bin\pdftotext.exe" set "HAS_PDFTOTEXT=1"
if "%HAS_PDFTOTEXT%"=="1" (
    echo [OK] Poppler pdftotext.exe detected.
) else (
    echo [INFO] Poppler pdftotext.exe not found on PATH.
    echo        ScholarTrace will install Python pypdf as an automatic PDF fallback
    echo        (you can also install Poppler via: winget install oschwartz10612.Poppler).
)

REM --- 5. Setup Python virtual environment (.semantic-venv) with FastEmbed + pypdf ---
set "PY_CMD="
where py >nul 2>&1 && set "PY_CMD=py -3"
if not defined PY_CMD (
    where python >nul 2>&1 && set "PY_CMD=python"
)

if defined PY_CMD (
    echo [INFO] Python detected (%PY_CMD%). Configuring .semantic-venv ...
    if not exist ".semantic-venv\Scripts\python.exe" (
        %PY_CMD% -m venv .semantic-venv
        if errorlevel 1 (
            echo [WARN] Failed to create .semantic-venv; continuing with system Python fallback.
        )
    )
    if exist ".semantic-venv\Scripts\python.exe" (
        ".semantic-venv\Scripts\python.exe" -m pip install --upgrade pip --quiet
        echo [INFO] Installing fastembed, numpy, and pypdf into .semantic-venv ...
        ".semantic-venv\Scripts\python.exe" -m pip install --upgrade fastembed numpy pypdf
        if errorlevel 1 (
            echo [WARN] fastembed installation failed; ScholarTrace will use built-in TF-IDF fallback.
        ) else (
            echo [INFO] Pre-caching BAAI/bge-small-en-v1.5 local ONNX embedding model ...
            ".semantic-venv\Scripts\python.exe" -c "import os; from fastembed import TextEmbedding; d=os.path.expanduser('~/.cache/scholartrace_models'); os.makedirs(d, exist_ok=True); TextEmbedding('BAAI/bge-small-en-v1.5', cache_dir=d); print('[OK] BAAI/bge-small-en-v1.5 ready.')"
        )
    )
) else (
    echo [WARN] Python 3 not found on PATH.
    echo        Install Python 3.10+ (winget install Python.Python.3.11) for FastEmbed semantic detection.
)

REM --- 6. Ensure data directories exist WITHOUT overwriting any existing database ---
if not exist "data" mkdir "data"
if not exist "data\papers" mkdir "data\papers"
if not exist "data\uploads" mkdir "data\uploads"
if exist "data\scholartrace.db" (
    echo [OK] Existing database preserved at data\scholartrace.db.
) else (
    echo [INFO] No existing data\scholartrace.db found; a fresh database will be initialized on launch.
    echo        To transfer your Ubuntu corpus, copy data\scholartrace.db into the data\ folder.
)

echo.
echo [INFO] Verifying scholartrace.exe ...
scholartrace.exe stats --db data\scholartrace.db
if errorlevel 1 (
    echo [WARN] scholartrace.exe stats returned a non-zero exit code.
)

echo.
echo ========================================================================
echo   Setup complete! Double-click launch.bat to start ScholarTrace.
echo ========================================================================
if /i not "%~1"=="--no-pause" pause
exit /b 0

:build_fail
echo [ERROR] Failed building scholartrace.exe.
if /i not "%~1"=="--no-pause" pause
exit /b 1
