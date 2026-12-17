#!/usr/bin/env bash
# Builds the C++ programs into build/. Static linking, so the .exe files run on a PC
# without MSYS2 installed (e.g. the second laptop on demo day).
set -e
export PATH="/c/msys64/ucrt64/bin:$PATH"
cd "$(dirname "$0")"
mkdir -p build
FLAGS="-O3 -std=c++17 -Wall -Wextra -static"
g++ $FLAGS src/seq/table_seq.cpp -o build/table_seq.exe
g++ $FLAGS -fopenmp src/omp/table_omp.cpp -o build/table_omp.exe
g++ $FLAGS -fopenmp src/seq/route_seq.cpp -o build/route_seq.exe
g++ $FLAGS -fopenmp src/dist/master.cpp -o build/master.exe -lws2_32
g++ $FLAGS -fopenmp src/dist/worker.cpp -o build/worker.exe -lws2_32
echo "built: $(ls build | tr '\n' ' ')"
