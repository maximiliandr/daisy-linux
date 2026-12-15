"""Check release inputs and user-facing translations without a device or firmware."""
import ast
import csv
import gettext
import json
import re
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
subprocess.run(["python3", "-I", "-B", root / "kernel/imx486/check_modes.py"], check=True)
manifest = json.loads((root / "system/payload.json").read_text())
files = root / "system/files"
sources = {name for name, row in manifest.items() if row.get("kind") == "source"}
actual = {p.relative_to(files).as_posix() for p in files.rglob("*") if p.is_file()}
if actual != sources:
    raise SystemExit(f"Payload manifest differs from source tree: {sorted(actual ^ sources)}")

for name, row in manifest.items():
    if row.get("kind") == "input" and not re.fullmatch(r"[a-f0-9]{64}", row["sha256"]):
        raise SystemExit(f"Unpinned package input: {name}")

with (root / "system/packages.lock.tsv").open() as stream:
    packages = {r["package"]: r["version"] for r in csv.DictReader(stream, delimiter="\t")}
if packages.get("daisy-full-test") != "1.0_rc2-r8" or "netsurf" in packages:
    raise SystemExit("Package inventory does not match the candidate")

paths = {files / name for name in sources}
paths.update(root.glob("*.md"))
for directory in ("camera", "fingerprint", "first-login", "gtk", "kernel", "phoc", "system", "tools"):
    for pattern in ("*.md", "*.py"):
        paths.update((root / directory).rglob(pattern))
with tempfile.TemporaryDirectory() as work:
    mo = Path(work) / "daisy.mo"
    subprocess.run(["msgfmt", "--check", "-o", mo, root / "po/ru.po"], check=True)
    with mo.open("rb") as stream:
        catalog = gettext.GNUTranslations(stream)
    if catalog.info()["language"] != "ru" or catalog.gettext("Rear camera") == "Rear camera":
        raise SystemExit("Russian camera translation missing")
    for p in sorted(paths):
        name = p.relative_to(root).as_posix()
        if p.suffix == ".py" or (p.is_relative_to(files) and b"python3" in p.read_bytes()[:30].split(b"\n")[0]):
            tree = ast.parse(p.read_text(), filename=name)
            for node in ast.walk(tree):
                if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "_tr":
                    if node.args and isinstance(node.args[0], ast.Constant):
                        message = node.args[0].value
                        if message not in catalog._catalog:
                            raise SystemExit(f"Missing Russian catalog entry in {name}: {message}")
        if p.suffix == ".md":
            for target in re.findall(r"\[[^\]\n]+\]\(([^ )]+)\)", p.read_text()):
                if "://" not in target and not (p.parent / target.split("#")[0]).exists():
                    raise SystemExit(f"Broken link in {name}: {target}")
print(f"Verified {len(manifest)} payload entries and {len(packages)} package versions")
