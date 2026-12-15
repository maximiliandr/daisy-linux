#!/usr/bin/env bash
# The Goodix generator writes its local firmware-derived input in scratch space.
set -euo pipefail
if [[ $# != 3 && $# != 4 ]]; then
    echo 'Usage: modules.sh CONFIGURED_KERNEL_OUT [SENSOR_LIBRARY] GOODIX_SEGMENT NEW_DIRECTORY' >&2
    exit 2
fi
out=$(realpath -e "$1")
shift
check_args=()
if [[ $# == 3 ]]; then
    check_args=(--stock "$(realpath -e "$1")")
    shift
fi
segment=$(realpath -e "$1")
here=$(cd "$(dirname "$0")" && pwd)
umask 077
mkdir -- "$2"
work=$(realpath -e "$2")
test "$(cat "$out/include/config/kernel.release")" = 7.3.9-msm8953-daisy-rc1
test -s "$out/Module.symvers"
cp -r "$here/imx486" "$here/link-profile" "$here/../fingerprint/driver" "$here/../fingerprint/driver-wake" "$work/"
python3 "$work/imx486/check_modes.py" "${check_args[@]}"
(cd "$work/driver" && python3 profile.py "$segment")
(cd "$work/driver-wake" && python3 profile.py "$segment")
for module in imx486 imx486/baseline link-profile driver driver-wake; do
    make -s -C "$out" ARCH=arm64 LLVM=1 M="$work/$module" modules
done
bash "$here/haptics/build.sh" "$out" "$work/haptics"
