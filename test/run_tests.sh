#!/usr/bin/env bash
# Host unit tests for the S21 codec, the DaiBee cluster mapping, the dry-out and the self clean logic
# (no ESP-IDF needed).
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/test
g++ -std=c++20 -Wall -Wextra -Werror -I main \
    test/test_s21.cpp main/ac/S21Protocol.cpp main/ac/AcState.cpp \
    -o build/test/test_s21
g++ -std=c++20 -Wall -Wextra -Werror -I main \
    test/test_daibee_cluster.cpp main/zigbee/DaiBeeCluster.cpp main/bridge/SelfClean.cpp main/bridge/DryOut.cpp \
    main/ac/AcState.cpp \
    -o build/test/test_daibee_cluster
g++ -std=c++20 -Wall -Wextra -Werror -I main \
    test/test_dryout.cpp main/bridge/DryOut.cpp main/ac/AcState.cpp \
    -o build/test/test_dryout
g++ -std=c++20 -Wall -Wextra -Werror -I main \
    test/test_selfclean.cpp main/bridge/SelfClean.cpp main/bridge/DryOut.cpp main/ac/AcState.cpp \
    -o build/test/test_selfclean
./build/test/test_s21
./build/test/test_daibee_cluster
./build/test/test_dryout
./build/test/test_selfclean
