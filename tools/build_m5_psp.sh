#!/usr/bin/env bash
# The legacy 32-bit SDK requires execution outside the restricted sandbox.
set -euo pipefail
cd "$(dirname "$0")/.."
hunters_sdk=/home/pspdev/minpspw-sdk
hunters_libs=/home/pspdev/toolchains/legacy-psp-libs/root/usr/lib
export PATH="$hunters_sdk/bin:$PATH"
export LD_LIBRARY_PATH="$hunters_libs:$hunters_libs/i386-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
python3 tools/generate_m5_banks.py --check
python3 tools/generate_m5_overlay.py --check
# An interrupted legacy compiler can leave a newer, zero-byte output.
for object in m5-probe/*.o m5-probe/mph_m5.elf m5-probe/mph_m5.prx; do
    if [ -f "$object" ] && [ ! -s "$object" ]; then rm -- "$object"; fi
done
make -C m5-probe -j2
test -s m5-probe/EBOOT.PBP
psp-size m5-probe/mph_m5.elf
python3 tools/check_m5_memory.py m5-probe/mph_m5.elf --sfo m5-probe/PARAM.SFO
sha256sum m5-probe/EBOOT.PBP
