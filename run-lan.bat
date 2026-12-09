@echo off
setlocal
cd /d "%~dp0"
if not exist ".venv-lan\Scripts\python.exe" (
    python -m venv .venv-lan || goto failed
)
if not exist ".venv-lan\installed" (
    ".venv-lan\Scripts\python.exe" -m pip install -r "..\Code\smartbell-live\requirements.txt" -r "..\Code\smartbell-web\requirements.txt" || goto failed
    type nul > ".venv-lan\installed"
)
".venv-lan\Scripts\python.exe" run_lan.py || goto failed
exit /b 0
:failed
pause
exit /b 1
