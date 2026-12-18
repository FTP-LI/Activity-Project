"""Serial capture for B1: open COM port, reset target via ST-LINK, read greeting.

Usage: python serial_capture.py <port> <seconds> <raw_out> <txt_out>
Runs STM32_Programmer_CLI -rst after the port is open so the greeting from
the very first UART transmit after reset is captured.
"""
import subprocess
import sys
import time

import serial

cli = (r"C:\Users\27348\AppData\Local\stm32cube\bundles\programmer\2.24.0+st.1\bin"
       r"\STM32_Programmer_CLI.exe")


def main() -> int:
    port, seconds, raw_out, txt_out = sys.argv[1], float(sys.argv[2]), sys.argv[3], sys.argv[4]
    ser = serial.Serial(port, 115200, bytesize=8, parity="N", stopbits=1, timeout=0.1)
    ser.reset_input_buffer()
    print(f"[capture] {port} opened: 115200 8N1, encoding UTF-8")
    t0 = time.time()
    subprocess.run([cli, "-c", "port=SWD", "mode=UR", "-rst"],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30)
    print(f"[capture] ST-LINK reset issued at t+{time.time() - t0:.2f}s, reading {seconds:.0f}s ...")
    data = bytearray()
    t_end = time.time() + seconds
    while time.time() < t_end:
        data.extend(ser.read(64))
    ser.close()
    raw = bytes(data)
    with open(raw_out, "wb") as f:
        f.write(raw)
    text = raw.decode("utf-8", errors="replace")
    hexline = " ".join(f"{b:02X}" for b in raw)
    lines = [
        f"port={port} baud=115200 data=8 parity=N stop=1 flow=none encoding=UTF-8",
        f"capture_seconds={seconds:.1f} bytes={len(raw)}",
        "---- text ----",
        text.rstrip("\r\n"),
        "---- hex ----",
        hexline,
        f"check_greeting_utf8_bytes={'E5 BE 97 E6 8D B7 EF BC 81' in hexline}",
        f"ends_with_CRLF={raw.endswith('Hello EEPW & DigiKey 得捷！\r\n'.encode('utf-8'))}",
    ]
    report = "\n".join(lines)
    with open(txt_out, "w", encoding="utf-8") as f:
        f.write(report + "\n")
    print(report)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
