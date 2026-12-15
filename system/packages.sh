#!/bin/sh
# Build in an empty Linux directory. Supply the builder's own APK signing key.
set -eu
if [ "$#" -ne 5 ]; then
    echo "Usage: packages.sh APK_STATIC PINNED_INPUTS CAMERA SIGNING_KEY NEW_OUTPUT" >&2
    exit 2
fi
apk=$(realpath -e "$1")
inputs=$(realpath -e "$2")
camera=$(realpath -e "$3")
key=$(realpath -e "$4")
mkdir -- "$5"
out=$(realpath -e "$5")
src=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
python3 "$src/system/stage.py" "$inputs" "$camera" "$out/files"
sh "$src/first-login/stage.sh" "$out/first-login"
deps="daisy-hardware-test=1_rc1-r0 linux-postmarketos-qcom-msm8953=7.3.9_rc1-r0 daisy-first-login daisy-release-info gtk4.0=4.22.4-r0 phoc=0.55.1-r0 mpv ffmpeg font-dejavu py3-dbus py3-gobject3 polkit libcamera so:libopencv_features2d.so.412 so:libSDL2-2.0.so.0"
make_package() {
    name=$1 version=$2 files=$3 description=$4 dependencies=$5
    shift 5
    "$apk" mkpkg --files "$files" --sign-key "$key" --output "$out/$name-$version.apk" \
        --info "name:$name" --info "version:$version" --info arch:aarch64 \
        --info "description:$description" --info "depends:$dependencies" "$@"
}
make_package daisy-first-login 1.0_rc1-r2 "$out/first-login" "Daisy first-login PIN setup" \
    "dbus greetd-phrog libadwaita phoc py3-gobject3 python3 shadow" --info license:GPL-2.0-or-later
make_package daisy-full-test 1.0_rc2-r8 "$out/files" "Daisy RC2 bilingual release candidate" "$deps" \
    --info license:LicenseRef-Daisy-Internal --info "replaces:gtk4.0 phoc phosh daisy-release-info"
