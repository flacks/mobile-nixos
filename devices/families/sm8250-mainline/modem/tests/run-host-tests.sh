#!/usr/bin/env bash
set -euo pipefail

test_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
build_dir=$(mktemp -d)
trap 'rm -rf "$build_dir"' EXIT

cc -std=gnu11 -Wall -Wextra -Wpedantic -Werror \
  "$test_dir/test-sahara-manifest-loader.c" \
  -o "$build_dir/test-sahara-manifest-loader"
"$build_dir/test-sahara-manifest-loader"

cc -std=gnu11 -Wall -Wextra -Wpedantic -Werror \
  "$test_dir/test-sahara-loader-security.c" \
  -o "$build_dir/test-sahara-loader-security"
"$build_dir/test-sahara-loader-security"

cc -std=gnu11 -Wall -Wextra -Wpedantic -Werror -pthread \
  "$test_dir/test-sahara-protocol.c" \
  -o "$build_dir/test-sahara-protocol"
"$build_dir/test-sahara-protocol"

cc -std=gnu11 -Wall -Wextra -Wpedantic -Werror \
  "$test_dir/test-sahara-transport-fd.c" \
  -o "$build_dir/test-sahara-transport-fd"
"$build_dir/test-sahara-transport-fd"

cc -std=gnu11 -Wall -Wextra -Wpedantic -Werror -pthread \
  "$test_dir/test-efs-protocol.c" \
  -o "$build_dir/test-efs-protocol"
"$build_dir/test-efs-protocol"

cc -std=gnu11 -Wall -Wextra -Wpedantic -Werror \
  "$test_dir/../mhi-sahara-readonly.c" \
  -o "$build_dir/mhi-sahara-readonly"

printf 'PASS: generic Sahara manifest loader host tests\n'
