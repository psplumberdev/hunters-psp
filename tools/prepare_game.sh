#!/usr/bin/env bash
# Validate this exact ROM and generate the public checkout's available banks.
# Success is code generation, not complete coverage or a playable game.
set -euo pipefail
if [[ $# != 1 ]]; then
    echo "Usage: bash tools/prepare_game.sh '/path/to/Metroid Prime Hunters.nds'" >&2
    exit 2
fi
hunters_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
hunters_rom="$1"
hunters_venv="$hunters_root/.venv/bin"
mkdir -p "$hunters_root/logs"
python3 "$hunters_root/tools/inspect_rom.py" "$hunters_rom" \
    --report "$hunters_root/logs/rom-current.json" > "$hunters_root/logs/rom-current.log"
echo 'Exact supported ROM: PASS'
if ! "$hunters_venv/cmake" \
    -S "$hunters_root/vendor/MetroidPrimeHuntersRecomp" \
    -B "$hunters_root/build/hunters" -G Ninja \
    -DCMAKE_MAKE_PROGRAM="$hunters_venv/ninja" -DCMAKE_BUILD_TYPE=Release \
    -DNDSRECOMP_TOMLPP_HEADER="$hunters_root/vendor/toml.hpp" \
    -DMPH_PYTHON="$hunters_venv/python" "-DMPH_ROM=$hunters_rom" \
    -DMPH_ALLOW_MISSING_BANKS=ON > "$hunters_root/logs/hunters-configure.log" 2>&1; then
    tail -30 "$hunters_root/logs/hunters-configure.log"
    exit 1
fi
if ! "$hunters_venv/cmake" --build "$hunters_root/build/hunters" \
    --target mph_generate_banks -j2 > "$hunters_root/logs/hunters-generate.log" 2>&1; then
    tail -30 "$hunters_root/logs/hunters-generate.log"
    exit 1
fi
echo 'Available game-code generation: PASS'
python3 "$hunters_root/tools/bank_inventory.py"
