"""在临时目录执行参考代码自检，不访问 USB 板卡，不改动验收表。"""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import wave

HERE = Path(__file__).resolve().parent
TASKS = HERE.parents[1]
MODULES = {
    "01_环境搭建与LED串口": "bringup_ref.h",
    "02_麦克风连续采样": "mic_pcm.h",
    "03_USB免驱麦克风": "uac1_mic.h",
    "05_采样率切换": "rate_ref.h",
    "06_静音与音量": "gain_ref.h",
    "07_低功耗与恢复": "stream_ref.h",
}
WAV = TASKS / "04_录音与回放" / "工程" / "wav_check.py"


def run():
    with tempfile.TemporaryDirectory(dir=HERE, prefix="refcheck_") as tmp:
        d = Path(tmp)
        env = dict(os.environ, TMP=".", TEMP=".", TMPDIR=".")

        def command(cmd, expected=0):
            result = subprocess.run(cmd, cwd=d, env=env, capture_output=True)
            if result.returncode != expected:
                sys.stderr.buffer.write(result.stdout + result.stderr)
                raise SystemExit(f"unexpected exit {result.returncode}: {cmd[0]}")
            if result.stderr and expected == 0:
                sys.stderr.buffer.write(result.stderr)
            return result.stdout.decode("utf-8", "replace")

        for task, name in MODULES.items():
            shutil.copyfile(TASKS / task / "工程" / name, d / name)
        shutil.copyfile(HERE / "reference_test.c", d / "reference_test.c")
        opts = ["-save-temps=obj", "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic", "reference_test.c"]
        if shutil.which("gcc"):
            command(["gcc", *opts, "-lm", "-o", "reference_test.exe"])
            print(command([str(d / "reference_test.exe")]), end="")
        else:
            print("SKIP C execution: gcc missing")
        if shutil.which("arm-none-eabi-gcc"):
            command(["arm-none-eabi-gcc", "-mcpu=cortex-m33", "-mthumb", *opts, "-c", "-o", "reference_test.o"])
            print("PASS Cortex-M33 object compilation only")
        else:
            print("SKIP cross compilation: arm-none-eabi-gcc missing")

        cases = [
            (16000, 1, 15, 16000, False, 0), (48000, 1, 15, 48000, False, 0),
            (16000, 1, 9, 16000, False, 1), (48000, 1, 15, 16000, False, 1),
            (16000, 2, 15, 16000, False, 1), (16000, 1, 15, 16000, True, 1),
        ]
        for rate, channels, secs, wanted, silent, expected in cases:
            with wave.open(str(d / "sample.wav"), "wb") as w:
                w.setparams((channels, 2, rate, 0, "NONE", "not compressed"))
                unit = b"\0\0\0\0" if silent else b"\0\x10\0\xf0"
                w.writeframes(unit * (rate * channels * secs // 2))
            command([sys.executable, "-B", str(WAV), "sample.wav", "--hz", str(wanted)], expected)
        print("PASS B4 six synthetic WAV tests. No hardware measurements.")


if __name__ == "__main__":
    run()
