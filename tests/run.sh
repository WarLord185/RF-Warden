#!/bin/sh
# Builds and runs the host tests (needs gcc only). Run from anywhere.
set -e
cd "$(dirname "$0")"
C=../components/rfw_common
gcc -std=c11 -Wall -Wextra -g -fsanitize=address,undefined -I$C/include test_main.c $C/rfw_80211.c $C/rfw_detect.c -o test_runner
./test_runner
gcc -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -Istubs -I$C/include -I../controller/main \
    test_app.c ../controller/main/app.c $C/rfw_detect.c -lm -o test_app_runner
./test_app_runner
