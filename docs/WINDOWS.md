# ScholarTrace on Windows 10/11 (64-bit)

The existing C17 engine uses POSIX APIs for process creation, networking, threads and temporary files. The Windows build uses MSYS2's MSYS GCC and POSIX compatibility runtime, producing a Windows executable (`scholartrace.exe`). It does not require WSL or a Linux VM. It is not a runtime-free Win32 port. The existing React bundle, hashing algorithms, SQLite format and local/online analysis are unchanged.

## First-time setup

1. Install [MSYS2](https://www.msys2.org/) (default C:\msys64). For an alternate installation directory, set MSYS2_ROOT in your environment.
2. Open the **MSYS2 MSYS** terminal and run `pacman -Syu`. If asked to close the terminal, reopen it and run the command again until packages are current.
3. In Windows PowerShell or Command Prompt, clone this repository with Git for Windows (or download and extract the repository ZIP).
4. Open the ScholarTrace folder and double-click `setup-windows.bat`. Confirm package installation when prompted. It installs MSYS GCC, Make, curl and the UCRT64 Poppler PDF tools, then compiles the backend.
5. Double-click `launch.bat`. Edge or Chrome opens the same interface in app mode. Keep the launcher console open while using ScholarTrace; press Enter or Ctrl+C to stop its own backend gracefully.

If the default browser is installed in another location, set SCHOLARTRACE_BROWSER to the full Windows path to its executable. Set SCHOLARTRACE_PORT to change the default port 8080 if needed.

For terminal use, open MSYS2 MSYS, navigate to the repository and run:

```bash
export PATH="/usr/bin:/ucrt64/bin:$PATH"
make test
./scholartrace.exe serve --port 8080 --db data/scholartrace.db --web web
```

## OpenAlex configuration

Copy .env.example to .env only if you need to configure external providers, and set OPENALEX_API_KEY to your own key. The launcher loads supported credentials as data without executing the file. Never commit .env or share your keys. Online-assisted analysis still needs explicit consent and an internet connection.

## Existing papers and saved reports

The GitHub repository does **not** contain the locally indexed database or downloaded PDFs. A new clone starts with an empty repository. To migrate your existing corpus, stop ScholarTrace and any import jobs on Ubuntu, back up the entire data folder, and copy it into the Windows checkout before launching. If stored source file paths are absolute Ubuntu paths, those paths may need to be adjusted or the papers reimported; indexed text and report data are stored in SQLite. Do not have both platforms write to the same live database. Alternatively, add papers or use online discovery from the GUI.

## Ubuntu

Nothing changes: `make`, then `./launch.sh`. The Linux executable and Windows executable are separate build artifacts. Do not commit either.

## Validation

The cross-platform workflow runs the same C test suite (including PDF extraction and database persistence) and a local server/analysis smoke test on Ubuntu and Windows. Live OpenAlex access needs separate credentials and an online test; the automated test uses a synthetic local fixture.
