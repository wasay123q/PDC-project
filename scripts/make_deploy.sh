#!/usr/bin/env bash
# Packs everything a second machine needs to run a worker into deploy/worker_pack/.
# Copy that folder to the other PC (USB drive or network share) and run run_worker.bat there.
# Usage: bash scripts/make_deploy.sh [DATE ...]   (default: all prepared flood dates)
set -e
cd "$(dirname "$0")/.."
OUT=deploy/worker_pack
rm -rf "$OUT"; mkdir -p "$OUT/data_flood/prepared"
cp build/worker.exe "$OUT/"
DATES=("$@")
if [ ${#DATES[@]} -eq 0 ]; then
  for f in data_flood/prepared/graph_20*.bin; do d=${f#*graph_}; DATES+=("${d%.bin}"); done
fi
for d in "${DATES[@]}"; do
  cp "data_flood/prepared/graph_$d.bin" "data_flood/prepared/points_$d.bin" "$OUT/data_flood/prepared/"
done
cat > "$OUT/run_worker.bat" <<'EOF'
@echo off
rem Usage: run_worker.bat MASTER_IP [NAME] [THREADS]
if "%~1"=="" (echo Usage: run_worker.bat MASTER_IP [NAME] [THREADS] & exit /b 1)
set NAME=%~2
if "%NAME%"=="" set NAME=%COMPUTERNAME%
set THREADS=%~3
if "%THREADS%"=="" set THREADS=%NUMBER_OF_PROCESSORS%
cd /d "%~dp0"
worker.exe --master %~1:5555 --name %NAME% --threads %THREADS%
EOF
echo "deploy pack for: ${DATES[*]}"
du -sh "$OUT"
