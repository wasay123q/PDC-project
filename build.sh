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
echo "built: $(ls build)"
