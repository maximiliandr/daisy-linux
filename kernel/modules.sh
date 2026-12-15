#!/usr/bin/env bash
# Build in private scratch space so generated factory inputs stay out of Git.
set -euo pipefail
if [[ $# != 4 ]]; then
    echo 'Usage: modules.sh CONFIGURED_KERNEL_OUT SENSOR_LIBRARY GOODIX_SEGMENT NEW_DIRECTORY' >&2
    exit 2
fi
out=$(realpath -e "$1")
sensor=$(realpath -e "$2")
segment=$(realpath -e "$3")
here=$(cd "$(dirname "$0")" && pwd)
umask 077
mkdir -- "$4"
work=$(realpath -e "$4")
test "$(cat "$out/include/config/kernel.release")" = 7.3.9-msm8953-daisy-rc1
test -s "$out/Module.symvers"
cp -r "$here/imx486" "$here/link-profile" "$here/../fingerprint/driver" "$here/../fingerprint/driver-wake" "$work/"
python3 "$work/imx486/prepare.py" "$sensor"
(cd "$work/driver" && python3 profile.py "$segment")
(cd "$work/driver-wake" && python3 profile.py "$segment")
for module in imx486 imx486/baseline link-profile driver driver-wake; do
    make -s -C "$out" ARCH=arm64 LLVM=1 M="$work/$module" modules
done
bash "$here/haptics/build.sh" "$out" "$work/haptics"
