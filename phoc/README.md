# Phoc 0.55.1 on Daisy

Phoc is the Wayland compositor under the Phosh shell. A crash here can take down the desktop even when the camera process closes normally. The two patches below reconstruct the eight changed Phoc source files from the Daisy V8 build. They touch different files and can be studied separately.

| Patch | Behaviour |
| --- | --- |
| [Cancel pending frame notifications](0001-frame-done.patch) | Queue at most one idle callback for a hidden window. Cancel it when the window is unmapped or destroyed. Check the surface again before sending the notification. |
| [Rotation, layers and shutdown](0002-rotation-and-layers.patch) | Resize a settled, folded panel without starting another slide. Allow an optional hold of the last frame during a rotation. Release output resources before destroying their renderer. |

The first patch is the smallest change for investigating the window-close crash. Both patches together match the source used for the tests below. Do not apply a second copy of the frame notification fix to a tree that already contains it.

## Check the changes

Use the [Phoc 0.55.1 release archive](https://sources.phosh.mobi/releases/phoc/phoc-0.55.1.tar.xz). The SHA-256 of the archive used here is `cf214a69e02011fd1003f18ab594e6eb3ddb264b9d8e3d9f3efbae1c77979377`. Work on a clean, disposable extraction. From the root of this repository, set `PHOC_SRC` to the absolute path of the extracted phoc-0.55.1 directory.

```sh
(
    set -eu
    change="$PWD/phoc"
    cd "${PHOC_SRC:?Set PHOC_SRC to a clean disposable Phoc 0.55.1 tree}"
    test -f src/xdg-toplevel.c
    for file in 0001-frame-done.patch 0002-rotation-and-layers.patch
    do
        git apply --whitespace=error --check "$change/$file"
        git apply --whitespace=error "$change/$file"
    done
)
```

### Build context

The reference build used Alpine's preparation of the bundled wlroots 0.20.0. If building directly from the release archive, apply the included wlroots revert once. Skip this step if the distribution recipe already applied it. Run from the extracted Phoc source directory.

```sh
patch -Np1 -d subprojects/wlroots-0.20.x < subprojects/packagefiles/wlroots/0001-Revert-layer-shell-error-on-0-dimension-without-anch.patch
```

The build used Meson with `-Dembed-wlroots=enabled --default-library=static -Db_lto=true -Db_pie=true -Dtests=false -Dman=false --wrap-mode=nodownload` and the target `src/phoc`. This is a source comparison against an existing build. A fresh distribution build, full test suite and package installation are outside this check.

## Rotation modes

Leaving `DAISY_ROTATION_HOLD` unset disables frame retention. The window lifetime, panel and shutdown fixes still apply. The value `0` observes rotations and caches a frame for diagnostics. With `1`, eligible DRM rotations may submit a previous buffer until the layout transaction finishes. Layer changes and explicit concealment cancel the hold. Test lock-screen transitions in an isolated session before experimenting with retention. Debug output can contain surface names and process memory addresses. Keep raw logs private.

## What was tested

The two patches applied cleanly to the verified release. All eight resulting Phoc files matched the corresponding V8 sources byte for byte. Reversing the patches restored those eight files exactly. The bundled wlroots preparation also applied, with a one-line offset in each of two hunks.

On 13 December 2026 the previous build crashed in a deferred frame notification around the time a camera window closed. In a separate callback model, the new handlers avoided sending to a missing surface after unmap and destruction. A burst of 32 requests queued one callback. The model alone cannot identify every cause of a session restart.

The combined build ran on one Mi A2 Lite. An isolated headless compositor on that phone exercised 48 GTK windows in 24 cycles. The regular desktop also started after a normal reboot. These tests did not cover all lock-screen transitions or other phones. The extracted first patch alone has not been run on the phone.

The patches use [GPL version 3 or later](../LICENSES/GPL-3.txt). Keep the original Phoc notices. This directory contains no upstream archive, compositor binary, session log or deployment script.
