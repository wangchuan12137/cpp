#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p build
${CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    test_core.c -o build/test_core
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 ./build/test_core
${CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    test_time.c -o build/test_time
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 ./build/test_time
${CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    test_batch.c ../userspace/ttp_batch.c ../userspace/ttp_bulk_sender.c \
    -o build/test_batch
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 ./build/test_batch
