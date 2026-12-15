import os, signal, sys, time
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
import release_runtime as runtime
from enrollment import Refused
from gi.repository import GLib
from profile import LIVE, SELECTION, enabled_entries, private_read
for name in ('ready','armed'):
    (LIVE/'gate'/name).unlink(missing_ok=True)
if not enabled_entries(private_read(SELECTION)):
    while True:
        signal.pause()
while True:
    try:
        runtime.bind()
        break
    except (Refused,GLib.Error,FileNotFoundError):
        time.sleep(1)
gate=Path(__file__).resolve().parent/'gate_new.py'
os.execv('/usr/bin/python3',['/usr/bin/python3','-I','-B',str(gate)])
