# Console and Phoc in R9-rc6

[Console launcher files](overlay/) mirror the target filesystem. Copy them into a staging root owned by root. Set `/usr/local/bin/kgx` to 0755 and the four other files to 0644. The desktop entry and D-Bus service use the local wrapper. It selects the Cairo GTK renderer for Console and restores the session renderer for child commands. The build identifier belongs at `/etc/daisy-build`.

## Reproduce the Phoc executable

Start with the exact AArch64 `/usr/bin/phoc` from R9-rc5 (APK version 0.55.1-r0). Use Python 3 and GNU binutils with ELF64 little-endian support. Supply a new output path on the build host. The [script](rebuild_phoc.py) rejects other input digests and will not overwrite an existing output.

```sh
python3 -I -B r9/desktop/rebuild_phoc.py /path/to/rc5/usr/bin/phoc ./phoc.rc6
```

| File | SHA-256 |
|---|---|
| Original | `fc1f30b9479a51f81aa670ce5e47a49eb1e251a5807ca6f4477acc1aa1389982` |
| Reproduced | `bf56613ed489c898288d0138d9e3abfcbf0ce24aed06f9f721edcaed430e3b87` |

The script removes debug sections and corrects the embedded Xwayland path to `/usr/bin/Xwayland`. It checks ELF properties and the expected output digest. The reference output matched rc6 byte for byte. Install the result as `/usr/bin/phoc` with mode 0755 in the staging root. This is a local binary modification. It leaves the APK database unchanged, so a file integrity check may report a difference and a package update may replace it. The original package version alone does not reproduce the output. For the underlying component, see [Phoc sources and changes](../../phoc/).
