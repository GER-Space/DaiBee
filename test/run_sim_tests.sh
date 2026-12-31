#!/usr/bin/env bash
# End-to-end tests: firmware S21 code (host build with shims) against tools/s21sim.py.
# Linux or WSL only (uses a pseudo-terminal). Needs g++ and pyserial.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/test
g++ -std=c++20 -Wall -Wextra -Werror -I test/sim/shim -I main \
    test/sim/harness.cpp test/sim/shim/shim.cpp \
    main/ac/S21Aircon.cpp main/ac/S21Link.cpp main/ac/S21Protocol.cpp main/ac/AcState.cpp main/bridge/DryOut.cpp main/bridge/SelfClean.cpp \
    -o build/test/s21_harness
HARNESS="$PWD/build/test/s21_harness" python3 test/sim/test_sim.py "$@"
