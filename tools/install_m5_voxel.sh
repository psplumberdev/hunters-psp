#!/usr/bin/env bash
# Mount the existing VirtualBox share, install the complete tester, and verify.
set -euo pipefail
hunters_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
hunters_bundle="$hunters_root/build/MPH_M5_CONTINUATION_V24"
hunters_share=/mnt/voxelrw
hunters_dest="$hunters_share/MPH_M5_CONTINUATION_V24"
cd "$hunters_bundle"
sha256sum -c SHA256SUMS
if ! mountpoint -q "$hunters_share"; then
    sudo mount -t vboxsf -o "rw,uid=$(id -u),gid=$(id -g)" Voxel "$hunters_share"
fi
if [ "$(findmnt -rn -M "$hunters_share" -o FSTYPE)" != vboxsf ] ||
   [ "$(findmnt -rn -M "$hunters_share" -o SOURCE)" != Voxel ]; then
    echo 'Expected the VirtualBox Voxel share at /mnt/voxelrw; no files copied.' >&2
    exit 1
fi
mkdir -p "$hunters_dest/data"
cp EBOOT.PBP INSTALL.txt expected-host.txt SHA256SUMS "$hunters_dest/"
cp data/arm9.bin data/arm7.bin data/header.bin data/game.nds "$hunters_dest/data/"
cp "$hunters_bundle.zip" "$hunters_share/MPH_M5_CONTINUATION_V24.zip"
cmp "$hunters_bundle.zip" "$hunters_share/MPH_M5_CONTINUATION_V24.zip"
cd "$hunters_dest"
sha256sum -c SHA256SUMS
sync
printf 'Installed and verified: %s/EBOOT.PBP\n' "$hunters_dest"
