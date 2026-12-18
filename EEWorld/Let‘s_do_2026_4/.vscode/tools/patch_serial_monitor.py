"""Patch VS Code Serial Monitor extension (ms-vscode.vscode-serial-monitor 0.13.1)
to decode serial bytes with a streaming UTF-8 TextDecoder.

Why: the extension ships `e.toString("utf8")` on every USB data chunk, so a
3-byte Chinese character split across two chunks turns into U+FFFD (得���！).
Streaming decode keeps the incomplete tail bytes until the next chunk.

Run:  python .vscode/tools/patch_serial_monitor.py
Idempotent; keeps a timestamped .bak_* copy next to extension.js.
After the extension updates, run this script again and reload VS Code.
"""
import glob
import os
import shutil
import sys
import time

BASE = os.path.expandvars(r"%USERPROFILE%\.vscode\extensions\ms-vscode.vscode-serial-monitor-*")
A1 = 'this.encoding="utf8",this.dataBits=8'
B1 = 'this.encoding="utf8",this._utf8Td=new TextDecoder("utf-8"),this.dataBits=8'
A2 = 'toString:e.toString(this.encoding)'
B2 = 'toString:this._utf8Td.decode(e,{stream:true})'


def main() -> int:
    dirs = glob.glob(BASE)
    if not dirs:
        print("Serial Monitor extension not found under", BASE)
        return 1
    p = os.path.join(sorted(dirs)[-1], "dist", "extension.js")
    s = open(p, encoding="utf-8").read()
    if "this._utf8Td" in s:
        print("already patched:", p)
        return 0
    if s.count(A1) != 1 or s.count(A2) != 1:
        print("unexpected extension.js layout, patch not applied:", p)
        return 2
    bak = p + ".bak_" + time.strftime("%Y%m%d_%H%M%S")
    shutil.copy2(p, bak)
    s = s.replace(A1, B1).replace(A2, B2)
    open(p, "w", encoding="utf-8").write(s)
    print("patched:", p)
    print("backup :", bak)
    return 0


if __name__ == "__main__":
    sys.exit(main())
