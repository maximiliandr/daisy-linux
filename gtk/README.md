# GTK 4.22.4 rendering patches

These are the two source changes used together in the Daisy test library
(build D, AArch64 musl, 2 December 2026). They apply to GTK 4.22.4. The
reference package recipe was Alpine `gtk4.0` 4.22.4-r0. Its separate
`32b.patch` touches the Vulkan image implementation and is outside this
series. Keep that patch when rebuilding the distribution package.

## What changes

1. `0001-gsk-specialize-default-hints-no-aa.patch` is the Daisy GSK change.
   The GPU node processor selects a linear-gradient shader variant only
   when supersampling is off and **every** stop in the current chunk has
   a transition hint exactly equal to 0.5. This includes the stop duplicated
   for padding. Custom hints, mixed chunks and supersampling keep the
   general calculation. Rebuild GTK to regenerate both the shader and
   its C interface together.
2. `0002-gdk-gl-report-partial-damage.patch` backports the condition found
   in [GTK 4.22.5](https://gitlab.gnome.org/GNOME/gtk/-/blob/4.22.5/gdk/gdkglcontext.c).
   When EGL supports swap with damage, GDK can send the painted rectangles
   for a partial redraw. The patched file matches the 4.22.5 file byte for
   byte. Skip this patch on sources that already contain the fix.

The patches do not change desktop settings. The shadow cache experiment
failed pixel comparisons and is excluded. No runtime shader replacement
is involved.

## Build the library in a fresh directory

Use a GTK development environment with Meson, Ninja, Git, Python 3 and
the GTK build dependencies. For the reference configuration use the
build dependencies of the matching distribution recipe, including its
documentation, introspection, Vulkan, X11, Wayland and printing tools.
Run the following from the root of this repository in a clean workspace.
The source checksum comes from the reference APKBUILD.

~~~sh
set -eu
patchdir="$PWD/gtk"
work=$(mktemp -d)
cd "$work"
curl -fLO https://download.gnome.org/sources/gtk/4.22/gtk-4.22.4.tar.xz
echo 'f474174c27fec97b26809ae28ded2923f37e82fd25783ce31bbee40a99a02e5f9ce517583f0e499d91289e6b0ebae8e2dc249cba721d827ee35c7b867378797d  gtk-4.22.4.tar.xz' | sha512sum -c -
tar -xf gtk-4.22.4.tar.xz
cd gtk-4.22.4
one="$patchdir/0001-gsk-specialize-default-hints-no-aa.patch"
two="$patchdir/0002-gdk-gl-report-partial-damage.patch"
git apply --check "$one" "$two"
git apply "$one" "$two"
sha256sum -c - <<'SUMS'
fca8551d0b888712b52ad8c83c83161798cf6ad54e73ef08de63cab74f3a2099  gsk/gpu/gskgpunodeprocessor.c
0ac53bb0ad811ef28489cc3cd1a73ce776cdef7b6b24096e643fe09d9bcdf7e6  gsk/gpu/shaders/gskgpulineargradient.glsl
f68e33b794a10b5bc8803d11030a816312cd99fa0b789385843089065c637596  gdk/gdkglcontext.c
SUMS
meson setup output --prefix=/usr --buildtype=plain \
  -Ddocumentation=true -Dintrospection=enabled -Dbroadway-backend=true \
  -Dprint-cups=enabled -Dman-pages=true -Dbuild-tests=false -Dbuild-testsuite=false
ninja -C output gtk/libgtk-4.so.1.2200.4
~~~

This builds the library for the build environment. Distribution compiler
flags, dependencies and packaging can affect the resulting binary. To
deploy, integrate the two patches into a matching GTK source package,
rebuild that package and keep the original package available for rollback.
The commands above leave system libraries untouched.

To reverse the source changes in that same shell, run

~~~sh
git apply --reverse --check "$two" "$one"
git apply --reverse "$two" "$one"
~~~

Use a fresh build directory after reverting. For an installed package,
restore the original package through the package manager and restart
affected applications. Recheck both changes before porting to a new GTK
release.

## Scope of testing

The isolated GDK test reduced median client-reported damage from 100% to
1.80% of the buffer on a small Wayland animation. Six cropped comparisons
at two held positions matched. Damage area alone cannot measure GPU time.

The isolated GSK test matched the reference images with supersampling
both on and off, including hard edges and gradients spanning several
chunks. A fixed-scene replay measured 71.14 ms mean render-call time
with the change versus 96.02 ms averaged over the surrounding baseline
runs. Each run measured 20 frames. The combined build passed application
launch and visual checks on Daisy. Live application frame rates and
performance on other drivers remain unmeasured by those tests.

## License and credits

GTK belongs to its respective contributors. Retain the notices and
`COPYING` from the [upstream sources](https://gitlab.gnome.org/GNOME/gtk/-/tree/4.22.4).
The GDK source credits Emmanuele Bassi and allows LGPL-2.0-or-later.
This series is distributed under [LGPL-2.1-or-later](../LICENSES/LGPL-2.1.txt),
consistent with the GTK package. The GDK fix is upstream work and the
GSK specialization was developed for the Daisy project.
