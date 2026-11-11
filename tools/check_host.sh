#!/usr/bin/env bash
# Offline after the pinned sources, local header and venv have been installed.
set -euo pipefail
hunters_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
hunters_build="$hunters_root/build/recompiler"
hunters_venv="$hunters_root/.venv/bin"
mkdir -p "$hunters_root/logs"
run_check() {
    local name="$1"
    shift
    if "$@" > "$hunters_root/logs/$name.log" 2>&1; then
        echo "$name: PASS"
    else
        local code=$?
        echo "$name: FAIL (exit $code)"
        tail -30 "$hunters_root/logs/$name.log"
        return "$code"
    fi
}
run_check recompiler-configure "$hunters_venv/cmake" \
    -S "$hunters_root/vendor/ndsrecomp/recompiler" -B "$hunters_build" \
    -G Ninja -DCMAKE_MAKE_PROGRAM="$hunters_venv/ninja" \
    -DCMAKE_BUILD_TYPE=Release \
    -DNDSRECOMP_TOMLPP_HEADER="$hunters_root/vendor/toml.hpp"
run_check recompiler-build "$hunters_venv/cmake" --build "$hunters_build" \
    --target nds_recompile armv5te_decode_test interpreter_cycle_test codegen_golden_test -j2
run_check rom-verifier-tests python3 -m unittest discover \
    -s "$hunters_root/tools" -p 'test_*.py' -v
run_check armv5te-decode "$hunters_build/armv5te_decode_test"
run_check interpreter-cycles "$hunters_build/interpreter_cycle_test"
run_check codegen-golden "$hunters_venv/ctest" --test-dir "$hunters_build" \
    -R '^codegen_golden$' --output-on-failure
echo 'Host prerequisite checks passed; PSP execution and gameplay are not tested.'
