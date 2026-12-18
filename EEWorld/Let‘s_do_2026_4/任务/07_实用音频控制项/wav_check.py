"""Inspect PCM16 mono recordings. Python 3.10+, standard library only."""
import argparse
import array
import math
import sys
import wave
from pathlib import Path


def analyze(path, hz=16000, minimum=10.0):
    with wave.open(str(path), "rb") as w:
        rate, channels, width = w.getframerate(), w.getnchannels(), w.getsampwidth()
        frames = w.getnframes()
        if (rate, channels, width) != (hz, 1, 2):
            raise ValueError(f"expected {hz} Hz mono PCM16, got {rate} Hz, {channels} ch, {8*width} bits")
        count = energy = peak = clipped = zeros = longest = 0
        while raw := w.readframes(4096):
            pcm = array.array("h", raw)
            if sys.byteorder != "little":
                pcm.byteswap()
            for x in pcm:
                peak = max(peak, abs(x))
                energy += x*x
                clipped += x in (-32768, 32767)
                zeros = zeros+1 if x == 0 else 0
                longest = max(longest, zeros)
            count += len(pcm)
    if count != frames or not count:
        raise ValueError(f"empty or truncated file: header={frames}, decoded={count}")
    duration = count / rate
    rms = math.sqrt(energy / count)
    db = 20 * math.log10(rms / 32768) if rms else float("-inf")
    print(f"{path} | {rate} Hz mono PCM16 | frames={count} duration={duration:.4f} s")
    print(f"peak={peak} rms={rms:.2f} RMS_dBFS={db:.2f} rail_samples={clipped} longest_zero_ms={1000*longest/rate:.2f}")
    if duration < minimum:
        raise ValueError(f"duration below {minimum:g} seconds")
    if not peak:
        raise ValueError("all samples are zero; unsuitable for the spoken recording test")
    if clipped or longest >= rate // 10:
        print("REVIEW: check rail hits and long zero runs against intentional pauses or mute.")
    print("File checks passed. Confirm USB source, stability and playback separately.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wav", type=Path)
    parser.add_argument("--hz", type=int, choices=(16000, 48000), default=16000)
    parser.add_argument("--min-seconds", type=float, default=10.0)
    args = parser.parse_args()
    if not math.isfinite(args.min_seconds) or args.min_seconds < 0:
        parser.error("minimum duration must be nonnegative and finite")
    try:
        analyze(args.wav, args.hz, args.min_seconds)
    except (ValueError, OSError, EOFError, wave.Error) as error:
        print(f"CHECK FAILED: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
