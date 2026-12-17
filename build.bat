@echo off
rem Builds the C++ programs into build\ using MSYS2's g++ (no bash or WSL needed).
rem Run from PowerShell or cmd in the project folder:   .\build.bat
rem Static linking, so the .exe files run on a PC without MSYS2 (e.g. the second laptop).
setlocal
cd /d "%~dp0"
set "PATH=C:\msys64\ucrt64\bin;%PATH%"
where g++ >nul 2>nul || (echo ERROR: g++ not found. Install MSYS2 GCC: see SETUP_ON_NEW_PC.txt & exit /b 1)
if not exist build mkdir build
set FLAGS=-O3 -std=c++17 -Wall -Wextra -static
echo Building table_seq.exe ...
g++ %FLAGS% src\seq\table_seq.cpp -o build\table_seq.exe || exit /b 1
echo Building table_omp.exe ...
g++ %FLAGS% -fopenmp src\omp\table_omp.cpp -o build\table_omp.exe || exit /b 1
echo Building route_seq.exe ...
g++ %FLAGS% -fopenmp src\seq\route_seq.cpp -o build\route_seq.exe || exit /b 1
echo Building master.exe ...
g++ %FLAGS% -fopenmp src\dist\master.cpp -o build\master.exe -lws2_32 || exit /b 1
echo Building worker.exe ...
g++ %FLAGS% -fopenmp src\dist\worker.cpp -o build\worker.exe -lws2_32 || exit /b 1
echo.
echo BUILD OK. Programs are in the build folder:
dir /b build
