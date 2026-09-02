#!/usr/bin/env bash
set -euo pipefail
family_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
module="$family_dir/default.nix"
source="$family_dir/modem/mhi-sahara-readonly.c"

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

[[ -f $source ]] || fail "missing generic Sahara loader source"
grep -Fq 'pname = "mhi-sahara-manifest-loader";' "$module" ||
  fail "family module does not build the generic Sahara loader"
grep -Fq 'src = ./modem/mhi-sahara-readonly.c;' "$module" ||
  fail "loader derivation is not bound to the reviewed source"
grep -Fq 'hardeningEnable = [' "$module" ||
  fail "loader package does not declare compiler hardening"
for flag in bindnow fortify3 pic relro stackprotector stackclashprotection; do
  grep -Fq "\"$flag\"" "$module" || fail "loader package omits hardening flag: $flag"
done
grep -Fq 'environment.systemPackages = [ saharaLoader ];' "$module" ||
  fail "loader is absent from the target system closure"
# shellcheck disable=SC2016
grep -Fq 'install -Dm0555 mhi-sahara-readonly "$out/bin/mhi-sahara-readonly"' "$module" ||
  fail "loader is not installed read-only in the system path"

printf 'PASS: generic Sahara manifest loader is packaged in the target closure\n'
