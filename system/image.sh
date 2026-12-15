#!/usr/bin/env bash
# Assemble an internal test image in a private Linux mount namespace.
set -euo pipefail
if [[ $# != 6 ]]; then
    echo "Usage: image.sh APK_STATIC BASE_RC2_RAW PACKAGES FONT_PACKAGES PUBLIC_KEY NEW_OUTPUT" >&2
    exit 2
fi
[[ $(id -u) == 0 && $(readlink /proc/self/ns/mnt) != "$(readlink /proc/1/ns/mnt)" ]] || {
    echo 'Run as root under unshare --mount --propagation private' >&2; exit 1;
}
apk=$(realpath -e "$1")
base=$(realpath -e "$2")
packages=$(realpath -e "$3")
fonts=$(realpath -e "$4")
public_key=$(realpath -e "$5")
[[ -f $base && -f $public_key && $public_key == *.pub ]]
openssl pkey -pubin -in "$public_key" -noout
mkdir -- "$6"
dest=$(realpath -e "$6")
root=$dest/mnt
image=$dest/daisy.img
mkdir "$root"
cp --reflink=auto --sparse=always "$base" "$image"
(cd "$dest"; echo '877941fb21fdd6658724104924db10fb9db8d4e46f2d93b91cfe77b8e0766a8f  daisy.img' | sha256sum -c -)
rv='' bv=''
cleanup() {
    if mountpoint -q "$root"; then umount -R "$root"; fi
    if [[ -n $bv ]]; then losetup -d "$bv"; fi
    if [[ -n $rv ]]; then losetup -d "$rv"; fi
}
trap cleanup EXIT
rv=$(losetup -f --show -o $((999424*512)) --sizelimit $((5226496*512)) "$image")
bv=$(losetup -f --show -o $((2048*512)) --sizelimit $((997376*512)) "$image")
mount -t ext4 -o nosuid,nodev "$rv" "$root"
mount -t ext2 -o nosuid,nodev "$bv" "$root/boot"
mount -t tmpfs -o mode=755 tmpfs "$root/run"
mount -t tmpfs -o mode=755 tmpfs "$root/dev"
for node in null zero random urandom; do touch "$root/dev/$node"; mount --bind "/dev/$node" "$root/dev/$node"; done
mount -t proc -o nosuid,nodev,noexec proc "$root/proc"
install -m644 "$public_key" "$root/etc/apk/keys/"
db=("$apk" --root "$root" --arch aarch64 --keys-dir "$root/etc/apk/keys" --no-network --interactive=no)
"${db[@]}" add "$packages/daisy-full-test-1.0_rc2-r8.apk" "$packages/daisy-first-login-1.0_rc1-r2.apk" \
    "$fonts/encodings-1.1.0-r0.apk" "$fonts/mkfontscale-1.2.4-r0.apk" "$fonts/font-dejavu-2.37-r6.apk"
"${db[@]}" del netsurf
chroot "$root" /sbin/depmod 7.3.9-msm8953-daisy-rc1
grep -q pmi8998_haptics "$root/usr/lib/modules/7.3.9-msm8953-daisy-rc1/modules.alias"
test -f "$root/var/lib/daisy-first-login/pending"
test ! -e "$root/var/lib/daisy-map-plus"
test -z "$(find "$root/etc/ssh" -name 'ssh_host_*_key' -print -quit)"
test -z "$(find "$root/home" "$root/root" -name authorized_keys -print -quit)"
test -z "$(find "$root/etc/sudoers.d" -type f -print -quit)"
python3 - "$root" "$packages" <<'PY'
import hashlib, os, sys
from pathlib import Path
root, packages = map(Path, sys.argv[1:])
shadow = {r.split(':')[0]: r.split(':')[1] for r in (root/'etc/shadow').read_text().splitlines()}
if shadow['user'] != '!daisy-first-pin-pending' or shadow['root'][0] not in '!*':
    raise SystemExit('Unexpected initial account state')
for stage in (packages/'files', packages/'first-login'):
    for src in stage.rglob('*'):
        dst = root / src.relative_to(stage)
        if src.is_symlink():
            if not dst.is_symlink() or src.readlink() != dst.readlink():
                raise SystemExit(f'Incorrect link {dst}')
        elif src.is_file():
            with src.open('rb') as a, dst.open('rb') as b:
                if dst.is_symlink() or hashlib.file_digest(a,'sha256').digest() != hashlib.file_digest(b,'sha256').digest():
                    raise SystemExit(f'Incorrect payload {dst}')
PY
(cd "$root/boot"; echo 'f37dfa8541c9b5b3e75c518799140cd16c640e9ed39f023ca62387a806f93502  vmlinuz' | sha256sum -c -)
sync -f "$root"
umount -R "$root"
e2fsck -fn "$rv"
e2fsck -fn "$bv"
gzip -n -3 -c "$image" > "$dest/daisy.img.gz"
(cd "$dest"; sha256sum daisy.img daisy.img.gz > SHA256SUMS)
