"""Reproduce the rc6 Phoc binary from its exact earlier package. Write to a new output only."""
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

INPUT = "fc1f30b9479a51f81aa670ce5e47a49eb1e251a5807ca6f4477acc1aa1389982"
OUTPUT = "bf56613ed489c898288d0138d9e3abfcbf0ce24aed06f9f721edcaed430e3b87"
def require(test, message):
    if not test:
        raise ValueError(message)

def sha(b):
    return hashlib.sha256(b).hexdigest()

def rebuild(data):
    require(sha(data) == INPUT, "Unexpected Phoc input")
    with tempfile.TemporaryDirectory() as d:
        src, dst = Path(d)/"input", Path(d)/"output"
        src.write_bytes(data)
        subprocess.run(["strip","-I","elf64-little","-O","elf64-little","--strip-debug","-o",str(dst),str(src)],check=True)
        b = bytearray(dst.read_bytes())
        require(data[:6] == b"\x7fELF\x02\x01" and data[18:20] == b"\xb7\0", "Expected AArch64")
        b[18:20] = data[18:20]
        # Keep the original suffix address for consumers of merged strings.
        suffix = b"/usr/bin/Xwayland\0"
        found = list(re.finditer(rb"[A-Za-z]:/[^\x00\r\n]{1,150}/sysroot/usr/bin/Xwayland\x00", b))
        require(len(found) == 1, "Unexpected Xwayland string count")
        start, end = found[0].span()
        require(end-start >= 2*len(suffix) and b[start:end] == data[start:end], "Unexpected string layout")
        b[start:end] = suffix.ljust(end-start-len(suffix),b"\0")+suffix
        expected = bytearray(data)
        expected[start:end] = b[start:end]
        for i,j in ((40,48),(60,64)):
            expected[i:j] = b[i:j]
        offset = struct.unpack_from("<Q",data,32)[0]
        size,count = struct.unpack_from("<HH",data,54)
        require(size == 56 and count == 11 and b[:64] == expected[:64], "ELF header")
        require(b[offset:offset+count*size] == data[offset:offset+count*size], "Program headers")
        executable = 0
        for index in range(count):
            kind, flags, pos, _, _, length, _, _ = struct.unpack_from("<IIQQQQQQ",data,offset+index*size)
            if kind != 1:
                continue
            require(b[pos:pos+length] == expected[pos:pos+length], "Loadable segment")
            if flags & 1:
                executable += 1
                require(b[pos:pos+length] == data[pos:pos+length], "Executable segment")
        require(executable == 1 and sha(b) == OUTPUT, "Unexpected output digest or toolchain")
        dst.write_bytes(b)
        def elf(path,option):
            return subprocess.check_output(["readelf","-W",option,str(path)])
        for option in ("-d","-r","--dyn-syms","-l"):
            require(elf(src,option) == elf(dst,option),option)
        require(b".debug_" not in elf(dst,"-S"), "Debug sections")
        return bytes(b)

if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: python3 rebuild_phoc.py INPUT NEW_OUTPUT")
    blob = rebuild(Path(sys.argv[1]).read_bytes())
    with Path(sys.argv[2]).open("xb") as out:
        out.write(blob)
    print(sha(blob))
