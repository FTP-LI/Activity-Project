"""Live serial monitor with streaming UTF-8 decode (COM7, 115200 8N1).

Usage: python serial_monitor.py [port] [baud]
VS Code's built-in Serial Monitor decodes each USB packet separately, which
splits multi-byte Chinese characters and shows mojibake. This script keeps an
incremental decoder, so 得捷！ is printed correctly. Ctrl+C to quit.
"""
import codecs
import sys
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM7"
baud = int(sys.argv[2]) if len(sys.argv) > 2 else 115200

try:
    ser = serial.Serial(port, baud, bytesize=8, parity="N", stopbits=1, timeout=0.1)
except Exception as exc:  # noqa: BLE001
    print(f"[monitor] cannot open {port} @ {baud}: {exc}")
    print("[monitor] 检查：板子接 CN1；COM7 未被 Serial Monitor 面板或其他串口工具占用")
    sys.exit(1)

print(f"[monitor] {port} {baud} 8N1 opened at {time.strftime('%H:%M:%S')}, incremental UTF-8, Ctrl+C to quit")
decoder = codecs.getincrementaldecoder("utf-8")("replace")
try:
    while True:
        chunk = ser.read(64)
        if chunk:
            text = decoder.decode(chunk)
            if text:
                sys.stdout.write(text)
                sys.stdout.flush()
        else:
            time.sleep(0.01)
except KeyboardInterrupt:
    pass
finally:
    ser.close()
    print(f"\n[monitor] closed at {time.strftime('%H:%M:%S')}")
