"""Local checks for the R9 source selection within the full Daisy checkout."""
import ast
import csv
import hashlib
import re
from pathlib import Path

here = Path(__file__).resolve().parent
root = here.parent


def require(test, message):
    if not test:
        raise SystemExit(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read_tsv(path):
    with path.open(encoding="utf-8", newline="") as stream:
        return list(csv.DictReader(stream, delimiter="\t"))


def checked_files(manifest, base):
    checked = set()
    for line in manifest.read_text(encoding="utf-8").splitlines():
        expected, rel = line.split("  ", 1)
        item = (base / rel).resolve()
        require(item.is_relative_to(base) and item not in checked, f"Invalid path {rel}")
        require(item.is_file() and digest(item) == expected, f"Source mismatch {rel}")
        checked.add(item)
    return checked


files = checked_files(here/"SHA256SUMS", root)
checked_files(here/"kernel/SHA256SUMS", here/"kernel")
checked_files(here/"external/SHA256SUMS", here/"external")
required = {root / x for x in ("README.md", "INSTALL.md", "BUILDING.md", "VERIFICATION.md", "RELEASE.md")}
required.update(f for f in here.rglob("*") if f.is_file() and f != here/"SHA256SUMS"
                and "__pycache__" not in f.parts)
require(required == files, f"Unexpected source layout {files ^ required}")

packages = read_tsv(here/"packages.lock.tsv")
versions = {r["package"]: r["version"] for r in packages}
require(len(packages) == len(versions) == 1203, "Package count")
for name, version in {"daisy-full-test": "1.0_rc2-r9",
                      "linux-postmarketos-qcom-msm8953": "7.3.11_rc1-r0",
                      "phoc": "0.55.1-r0"}.items():
    require(versions.get(name) == version, name)
for name, count in (("firmware-qcom-adreno-a530", 3), ("firmware-qcom-msm8953", 44)):
    rows = read_tsv(here/(name+".tsv"))
    require(len(rows) == len({row["path"] for row in rows}) == count, name)
    for row in rows:
        require(row["package"] == name and row["version"] == versions[name]
                and re.fullmatch("[a-f0-9]{64}", row["sha256"]), name)

require((here/"desktop/overlay/etc/daisy-build").read_text().strip() == "Daisy Linux R9-rc6", "Build ID")
overlay = here/"apps/overlay"
entries = read_tsv(here/"apps/overlay-modes.tsv")
listed = set()
for row in entries:
    item = overlay/row["path"].lstrip("/")
    require(item in files and row["mode"] in ("644","755")
            and digest(item) == row["sha256"], row["path"])
    listed.add(item)
require(len(listed) == len(entries) == 40 and
        listed == {f for f in files if overlay in f.parents}, "App overlay inventory")

for path in sorted(files):
    first = path.read_bytes()[:64].split(b"\n")[0]
    if path.suffix == ".py" or (first.startswith(b"#!") and b"python3" in first):
        ast.parse(path.read_bytes(), filename=str(path))
    if path.suffix == ".md":
        for link in re.findall(r"\[[^\]\n]+\]\(([^ )]+)\)", path.read_text(encoding="utf-8")):
            if "://" in link or link.startswith("mailto:"):
                continue
            doc, _, anchor = link.partition("#")
            dest = (path.parent/doc).resolve() if doc else path
            require(dest.is_relative_to(root) and dest.exists(), f"Broken link in {path.name} {link}")
            if anchor and dest.is_file() and dest.suffix == ".md":
                headings = re.findall(r"^#+\s+(.+)$", dest.read_text(encoding="utf-8"), re.M)
                names = [re.sub(r"[^\w -]", "", x.lower()).replace(" ", "-") for x in headings]
                require(anchor in names, f"Missing section in {path.name} {link}")
print(f"R9 sources verified, {len(files)} files, {len(packages)} APK entries, {len(entries)} app files")
