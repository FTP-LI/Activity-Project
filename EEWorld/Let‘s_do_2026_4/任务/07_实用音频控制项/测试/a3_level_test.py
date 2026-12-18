"""A3: set host mic volume 0 dB, -6 dB, mute, unmute. Record each and keep UART."""
import sys
import threading
import time
import wave
from pathlib import Path

import numpy as np
import serial
import sounddevice as sd

ROOT = Path(__file__).resolve().parents[3]
OUT = ROOT / "安装记录" / "A3_测试"
WAV = Path(__file__).resolve().parent
PORT = "COM7"


def find_device():
    apis = sd.query_hostapis()
    for i, d in enumerate(sd.query_devices()):
        name = d["name"]
        api = apis[d["hostapi"]]["name"]
        if d["max_input_channels"] > 0 and "NUCLEO" in name and api == "Windows WASAPI":
            return i, name
    return None, None


class Uart:
    def __init__(self, port):
        self.ser = serial.Serial(port, 115200, timeout=0.1)
        self.lines = []
        self.buf = ""
        self.lock = threading.Lock()
        self.stop = False
        self.th = threading.Thread(target=self._run, daemon=True)
        self.th.start()

    def _run(self):
        while not self.stop:
            chunk = self.ser.read(512)
            if not chunk:
                continue
            self.buf += chunk.decode("utf-8", "replace")
            while "\n" in self.buf:
                line, self.buf = self.buf.split("\n", 1)
                line = line.strip("\r")
                with self.lock:
                    self.lines.append(line)

    def since(self, n):
        with self.lock:
            return list(self.lines[n:])

    def mark(self):
        with self.lock:
            return len(self.lines)

    def close(self):
        self.stop = True
        self.th.join(timeout=1)
        self.ser.close()


def endpoint():
    from pycaw.pycaw import AudioUtilities

    for dev in AudioUtilities.GetAllDevices():
        name = dev.FriendlyName or ""
        if "NUCLEO" not in name:
            continue
        if AudioUtilities.GetEndpointDataFlow(dev.id) != "eCapture":
            continue
        return name, dev.EndpointVolume
    return None, None


def record(dev, seconds, path):
    frames = int(16000 * seconds)
    extra = sd.WasapiSettings(exclusive=True)
    rec = sd.rec(frames, samplerate=16000, channels=1, dtype="int16", device=dev, extra_settings=extra)
    sd.wait()
    x = np.asarray(rec[:, 0], dtype=np.int16)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(16000)
        w.writeframes(x.tobytes())
    xf = x.astype(np.float64)
    rms = float(np.sqrt(np.mean(xf * xf))) if len(xf) else 0.0
    peak = int(np.max(np.abs(x))) if len(x) else 0
    zeros = int(np.count_nonzero(x == 0))
    return rms, peak, zeros, len(x)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    dev, dname = None, None
    for _ in range(40):
        dev, dname = find_device()
        if dev is not None:
            break
        time.sleep(0.5)
    print("device", dev, dname, flush=True)
    if dev is None:
        sys.exit(1)

    ename, vol = endpoint()
    print("endpoint", ename, flush=True)
    if vol is None:
        sys.exit(2)
    vmin, vmax, vinc = vol.GetVolumeRange()
    print(f"range {vmin:.2f} .. {vmax:.2f} step {vinc:.2f} cur {vol.GetMasterVolumeLevel():.2f} mute {vol.GetMute()}", flush=True)

    uart = Uart(PORT)
    time.sleep(0.3)

    def wait_lvl(mark, token, timeout=2.0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            hit = [ln for ln in uart.since(mark) if token in ln]
            if hit:
                return hit[-1]
            time.sleep(0.05)
        return None

    def arm_db(db):
        vol.SetMute(0, None)
        # Step away first so a repeated 0 dB still produces a class request.
        if abs(vol.GetMasterVolumeLevel() - float(db)) < 0.1:
            vol.SetMasterVolumeLevel(-12.0 if db == 0 else 0.0, None)
            time.sleep(0.3)
        vol.SetMasterVolumeLevel(float(db), None)

    steps = [
        ("0db", lambda: arm_db(0), "LVL,db,0", 2.5),
        ("m6db", lambda: arm_db(-6), "LVL,db,-6", 2.5),
        ("mute", lambda: vol.SetMute(1, None), "LVL,mute,1", 1.5),
        ("unmute", lambda: vol.SetMute(0, None), "LVL,mute,0", 1.5),
    ]
    rows = []
    for name, action, token, seconds in steps:
        mark0 = uart.mark()
        action()
        seen = wait_lvl(mark0, token)
        recent = [ln for ln in uart.since(0) if ln.startswith(("LVL,", "CTRL,"))]
        print(f"set {name} -> {seen} recent {recent[-6:]}", flush=True)
        time.sleep(0.4)
        mark = uart.mark()
        rms, peak, zeros, n = record(dev, seconds, WAV / f"A3_{name}.wav")
        stats = [ln for ln in uart.since(mark) if ln.startswith("STAT,")]
        out_rms = []
        for ln in stats:
            if ",LVL," in ln:
                tail = ln.split(",LVL,")[-1]
                out_rms.append(tail)
        print(f"{name} wav_rms {rms:.1f} peak {peak} zeros {zeros}/{n} stat_lvl {out_rms}", flush=True)
        rows.append((name, seen, rms, peak, zeros, n, out_rms))

    vol.SetMute(0, None)
    vol.SetMasterVolumeLevel(0.0, None)
    time.sleep(0.5)
    text = "\n".join(uart.since(0))
    uart.close()
    log = OUT / "A3_level_log.txt"
    interesting = [ln for ln in text.splitlines() if ln.startswith(("LVL,", "CTRL,", "RATE,", "# ", "PWR,")) or ",LVL," in ln]
    log.write_text("\n".join(interesting) + "\n", encoding="utf-8")
    print("wrote", log, flush=True)
    for row in rows:
        print("ROW", row, flush=True)


if __name__ == "__main__":
    main()
