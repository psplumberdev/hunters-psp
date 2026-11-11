#!/usr/bin/env bash
# Repeat the identical bounded v20 startup workload on the host.
# PSP hardware reports the same BENCHMARK line in mph_m5.log.
set -euo pipefail
cd "$(dirname "$0")/.."

runs=${1:-3}
case "$runs" in
    ''|*[!0-9]*) echo "usage: $0 [positive-run-count]" >&2; exit 2 ;;
esac
test "$runs" -gt 0
test -x build/m5-ime/main || {
    echo "missing host diagnostic; run bash tools/check_m5_startup.sh first" >&2
    exit 2
}

out=logs/m5-benchmark-host.txt
: > "$out"
for run in $(seq 1 "$runs"); do
    log="build/m5-benchmark-host-$run.txt"
    status=0
    build/m5-ime/main > "$log" || status=$?
    test "$status" = 1
    line=$(grep -m1 '^BENCHMARK ' "$log")
    grep -q '^BENCHMARK .*guest_instructions=48665263 .*windows=1024 limit=256000000$' "$log"
    grep -q '^STOP=UNSUPPORTED_FALLTHROUGH CPU=ARM9$' "$log"
    grep -q '^AT_PC=0212521C ADDRESS_OR_TARGET=02125220$' "$log"
    printf 'RUN=%u %s\n' "$run" "$line" | tee -a "$out"
done

awk '
  {
    for (i=1; i<=NF; i++) {
      split($i,a,"=");
      if (a[1]=="startup_us") us[NR]=a[2];
      if (a[1]=="guest_kips") kips[NR]=a[2];
    }
  }
  END {
    for (i=1; i<=NR; i++) { sum_us+=us[i]; sum_kips+=kips[i]; }
    for (i=1; i<=NR; i++) for (j=i+1; j<=NR; j++) {
      if (us[j]<us[i]) { t=us[i]; us[i]=us[j]; us[j]=t; }
      if (kips[j]<kips[i]) { t=kips[i]; kips[i]=kips[j]; kips[j]=t; }
    }
    printf "SUMMARY runs=%u median_startup_us=%u median_guest_kips=%u mean_startup_us=%.0f mean_guest_kips=%.0f\n", NR, us[int((NR+1)/2)], kips[int((NR+1)/2)], sum_us/NR, sum_kips/NR;
  }
' "$out" | tee -a "$out"
