import wave
from pathlib import Path

import numpy as np
import sounddevice as sd

root = Path(r"C:\Users\27348\Desktop\Activity-Project\EEWorld")
base = next(p for p in root.iterdir() if p.name.startswith("Let"))
path = base / "任务" / "04_录音与回放" / "测试" / "B4_16k_mono.wav"
with wave.open(str(path), "rb") as w:
    rate = w.getframerate()
    raw = w.readframes(w.getnframes())
x = np.frombuffer(raw, dtype="<i2").astype(np.float32) / 32768.0
print("output device", sd.query_devices(kind="output")["name"], flush=True)
sd.play(x, rate)
sd.wait()
print("played", len(x) / rate, "s", flush=True)
