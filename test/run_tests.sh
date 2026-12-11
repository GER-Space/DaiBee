#!/usr/bin/env bash
# Host unit tests for the S21 codec (no ESP-IDF needed).
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/test
g++ -std=c++20 -Wall -Wextra -Werror -I main \
    test/test_s21.cpp main/ac/S21Protocol.cpp main/ac/AcState.cpp \
    -o build/test/test_s21
./build/test/test_s21
