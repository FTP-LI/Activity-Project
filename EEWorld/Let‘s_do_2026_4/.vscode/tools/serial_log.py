"""Record raw serial text from COM7 for N seconds (no reset), for B2 statistics.

Usage: python serial_log.py <port> <seconds> <out_txt> [out_csv]
Keeps an incremental UTF-8 decoder. If out_csv is given, lines starting with
STAT, are copied there as CSV rows (t_ms,samples,rate_hz,peak_pos,peak_neg,rms_raw,halves,fulls,overrun,dma_err).
"""
import codecs
import sys
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM7"
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 60.0
out_txt = sys.argv[3] if len(sys.argv) > 3 else "serial_log.txt"
out_csv = sys.argv[4] if len(sys.argv) > 4 else ""

try:
    ser = serial.Serial(port, 115200, bytesize=8, parity="N", stopbits=1, timeout=0.1)
except Exception as exc:  # noqa: BLE001
    print(f"[log] cannot open {port}: {exc}")
    print("[log] 请先在 Serial Monitor 面板点停止（释放 COM7）后重试")
    sys.exit(1)

decoder = codecs.getincrementaldecoder("utf-8")("replace")
text_parts = []
t0 = time.time()
print(f"[log] {port} 115200 8N1 opened, recording {seconds:.0f} s ...")
while time.time() - t0 < seconds:
    chunk = ser.read(256)
    if chunk:
        text_parts.append(decoder.decode(chunk))
text_parts.append(decoder.decode(b"", final=True))
ser.close()
text = "".join(text_parts)
with open(out_txt, "w", encoding="utf-8", newline="") as f:
    f.write(text)

stat_lines = [ln for ln in text.replace("\r", "").split("\n") if ln.startswith("STAT,")]
with open(out_txt, "a", encoding="utf-8") as f:
    f.write("\n")
if out_csv:
    with open(out_csv, "w", encoding="utf-8", newline="") as f:
        f.write("t_ms,samples,rate_hz,peak_pos,peak_neg,rms_raw,halves,fulls,overrun,dma_err\n")
        for ln in stat_lines:
            f.write(ln[len("STAT,"):] + "\n")

slots = [ln for ln in text.replace("\r", "").split("\n") if ln.startswith("SLOTS,")]
print(f"[log] bytes text len={len(text)}, SLOTS lines={len(slots)}, STAT lines={len(stat_lines)}")
if stat_lines:
    print("first:", stat_lines[0])
    print("last :", stat_lines[-1])
