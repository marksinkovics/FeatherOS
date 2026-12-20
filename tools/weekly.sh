#!/bin/bash
# The checks too slow for every commit or step: clang-tidy, ASan+UBSan unit tests, TSan tests.
# Run weekly, e.g. from cron. Logs go to build/weekly/.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 1
mkdir -p build/weekly
status=0
run() {
    local name=$1
    shift
    if "$@" >"build/weekly/$name.log" 2>&1; then
        printf 'ok    %s\n' "$name"
    else
        printf 'FAIL  %s (build/weekly/%s.log)\n' "$name" "$name"
        status=1
    fi
}
for arch in x86_64 aarch64; do
    KERNEL_TESTS=ON ./build.sh --arch "$arch" build >"build/weekly/build-$arch.log" 2>&1 || {
        printf 'FAIL  build %s (build/weekly/build-%s.log)\n' "$arch" "$arch"
        status=1
    }
done
run clang-tidy bash tools/quality.sh check clang-tidy-x86_64 clang-tidy-aarch64
run unit-asan-ubsan env SANITIZE=ON ./build.sh unit-test
run unit-tsan ./build.sh unit-test-tsan
exit "$status"
