@echo off
rem Packs what a second machine needs into deploy\worker_pack (no bash or WSL needed).
rem Run from PowerShell or cmd in the project folder:   .\make_deploy.bat
setlocal
cd /d "%~dp0"
if not exist build\worker.exe (echo ERROR: build\worker.exe missing - run .\build.bat first & exit /b 1)
if not exist build\table_omp.exe (echo ERROR: build\table_omp.exe missing - run .\build.bat first & exit /b 1)
if exist deploy\worker_pack rmdir /s /q deploy\worker_pack
mkdir deploy\worker_pack\data_flood\prepared
copy /y build\worker.exe deploy\worker_pack\ >nul
copy /y build\table_omp.exe deploy\worker_pack\ >nul
copy /y build\route_seq.exe deploy\worker_pack\ >nul
copy /y scripts\run_experiments.ps1 deploy\worker_pack\ >nul
copy /y data_flood\prepared\graph_20*.bin deploy\worker_pack\data_flood\prepared\ >nul
copy /y data_flood\prepared\points_20*.bin deploy\worker_pack\data_flood\prepared\ >nul
(
echo @echo off
echo rem Usage: run_worker.bat MASTER_IP [NAME] [THREADS]
echo if "%%~1"=="" ^(echo Usage: run_worker.bat MASTER_IP [NAME] [THREADS] ^& exit /b 1^)
echo set NAME=%%~2
echo if "%%NAME%%"=="" set NAME=%%COMPUTERNAME%%
echo set THREADS=%%~3
echo if "%%THREADS%%"=="" set THREADS=%%NUMBER_OF_PROCESSORS%%
echo cd /d "%%~dp0"
echo worker.exe --master %%~1:5555 --name %%NAME%% --threads %%THREADS%%
) > deploy\worker_pack\run_worker.bat
echo.
echo PACK OK: deploy\worker_pack  (copy this whole folder to the other machine)
dir /b deploy\worker_pack deploy\worker_pack\data_flood\prepared
