@echo off
rem Starts the dashboard (http://localhost:8000) on the MASTER laptop.
rem Run it next to the master:   .\run_dashboard.bat
rem The master must be started with  --serve 1  for the "What if?" re-plan buttons to work.
setlocal
cd /d "%~dp0"
if not exist dashboard\data\points.json (
  echo Building map layers once ...
  python dashboard\build_layers.py 2022-08-27 || exit /b 1
)
start "" http://localhost:8000
python dashboard\server.py 8000
