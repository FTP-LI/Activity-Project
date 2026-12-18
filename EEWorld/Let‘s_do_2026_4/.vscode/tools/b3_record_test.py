"""B3 host-side recording check: record from the Windows input device
'NUCLEO-H533RE UAC1 Mic' (MME, 16 kHz mono) and write WAV + per-second CSV.

Usage: python b3_record_test.py <seconds> <out_prefix>
Writes <out_prefix>.wav and <out_prefix>.csv (t_s,samples,rms_dbfs,peak_dbfs,rms_lin,peak_lin).
"""
import sys
import wave

import numpy as np
import sounddevice as sd

seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 8.0
prefix = sys.argv[2] if len(sys.argv) > 2 else "B3_record"
fs = 16000

cands = []
apis = sd.query_hostapis()
for i, d in enumerate(sd.query_devices()):
    if d["max_input_channels"] > 0 and "NUCLEO-H533RE UAC1 Mic" in d["name"]:
        cands.append((i, d, apis[d["hostapi"]]["name"]))
if not cands:
    print("device 'NUCLEO-H533RE UAC1 Mic' not found")
    sys.exit(1)
# MME is the most tolerant shared-mode API for USB Audio 1.0 mics
pick = next((c for c in cands if c[2] == "MME"), cands[0])
idx, dev, api = pick
print(f"recording {seconds:.1f} s from [{idx}] {dev['name']} ({api}) @ {fs} Hz mono ...", flush=True)
rec = sd.rec(int(round(seconds * fs)), samplerate=fs, channels=1, dtype="float32", device=idx)
sd.wait()
x = rec[:, 0].astype(np.float32)

# WAV PCM16
pcm = np.clip(x * 32767.0, -32768, 32767).astype("<i2")
with wave.open(prefix + ".wav", "wb") as w:
    w.setnchannels(1)
    w.setsampwidth(2)
    w.setframerate(fs)
    w.writeframes(pcm.tobytes())

rows = ["t_s,samples,rms_dbfs,peak_dbfs,rms_lin,peak_lin"]
n = len(x)
for s in range(int(np.ceil(n / fs))):
    seg = x[s * fs:(s + 1) * fs]
    if len(seg) == 0:
        break
    rms = float(np.sqrt(np.mean(seg * seg)))
    peak = float(np.max(np.abs(seg)))
    rd = 20 * np.log10(rms) if rms > 0 else -120.0
    pd = 20 * np.log10(peak) if peak > 0 else -120.0
    rows.append(f"{s+1},{len(seg)},{rd:.1f},{pd:.1f},{rms:.6f},{peak:.6f}")
with open(prefix + ".csv", "w", encoding="utf-8") as f:
    f.write("\n".join(rows) + "\n")

print("\n".join(rows))
