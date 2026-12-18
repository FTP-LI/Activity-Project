"""A3 静音/音量上位机（Qt 6 / PySide6）.

和任务 02 的波形窗口同一套暗色界面。上面一条滑块和静音键直接改 Windows
里这支麦的电平，串口确认板子已经照做。两条波形共用刻度：上边是 0 dB
参考，下边是静音和音量作用之后真正送给电脑的声音。

固件每 24 ms 打一行：V,<参考最小>,<参考最大>,<USB最小>,<USB最大>
运行：直接运行本文件，或 VS Code 任务“上位机: 静音与音量 (Qt)”。
依赖：Python 3.12 + PySide6 + pyserial + sounddevice + pycaw。
"""
import math
import sys
import time
from collections import deque
from pathlib import Path

import comtypes
import serial
import sounddevice as sd
from PySide6.QtCore import Qt, QThread, QTimer, Signal
from PySide6.QtGui import QColor, QFont, QPainter, QPen
from PySide6.QtWidgets import (
    QApplication, QFrame, QGridLayout, QHBoxLayout, QLabel, QLineEdit, QMainWindow,
    QPushButton, QSizePolicy, QSlider, QVBoxLayout, QWidget,
)

def _project_root():
    base = Path(sys.executable if getattr(sys, "frozen", False) else __file__).resolve()
    # Script and the exe both live in 任务\07_实用音频控制项\上位机_Qt.
    try:
        return base.parents[3]
    except IndexError:
        return base.parent


ROOT = _project_root()
OUT_DIR = ROOT / "安装记录" / "A3_测试"

BG = "#0c121c"
PANEL = "#121a28"
BORDER = "#2a3b52"
FG = "#e6edf5"
MUTED = "#8ea0b6"
GRID = "#1e2c40"
WAVE = "#9ec9db"
BLUE = "#6f93b0"
WARN = "#c4a15a"
RED = "#a85a5a"
GREEN = "#1c446f"

DARK_QSS = f"""
QMainWindow, QWidget {{ background: {BG}; color: {FG}; }}
QLabel {{ color: {FG}; }}
QLineEdit {{ background: {PANEL}; color: {FG}; border: 1px solid {BORDER}; border-radius: 0; padding: 4px 8px; font-family: Consolas; }}
QPushButton {{ background: {PANEL}; color: {FG}; border: 1px solid {BORDER}; border-radius: 0; padding: 6px 16px; }}
QPushButton:hover {{ border-color: {WAVE}; }}
QPushButton#startBtn {{ background: {GREEN}; border: 1px solid {BLUE}; color: {FG}; font-weight: 600; }}
QPushButton#stopBtn {{ background: #3a2428; border: 1px solid {RED}; color: {FG}; font-weight: 600; }}
QPushButton#muteBtn {{ background: {PANEL}; color: {FG}; border: 1px solid {BORDER}; border-radius: 0; padding: 8px 18px; font-size: 12pt; font-weight: 600; }}
QPushButton#muteBtn:checked {{ background: #3a2428; border: 1px solid {RED}; color: {FG}; }}
QSlider::groove:horizontal {{ height: 4px; background: {BORDER}; border-radius: 0; }}
QSlider::handle:horizontal {{ width: 12px; height: 16px; margin: -6px 0; background: {FG}; border-radius: 0; }}
QSlider::sub-page:horizontal {{ background: {WAVE}; border-radius: 0; }}
QFrame#card {{ background: {PANEL}; border: 1px solid {BORDER}; border-left: 2px solid {BLUE}; border-radius: 0; }}
"""


def _one(value):
    return value[0] if isinstance(value, tuple) else value


class HostLevel:
    """Windows capture endpoint for the NUCLEO mic. The slider talks to this."""

    def __init__(self):
        self.vol = None
        self.name = ""

    def open(self):
        from pycaw.pycaw import AudioUtilities

        for dev in AudioUtilities.GetAllDevices():
            name = dev.FriendlyName or ""
            if "NUCLEO" not in name:
                continue
            if AudioUtilities.GetEndpointDataFlow(dev.id) != "eCapture":
                continue
            self.vol = dev.EndpointVolume
            self.name = name
            return True
        return False

    def read(self):
        db = int(round(float(_one(self.vol.GetMasterVolumeLevel()))))
        mute = int(_one(self.vol.GetMute())) != 0
        return db, mute

    def set_db(self, db):
        self.vol.SetMute(0, None)
        self.vol.SetMasterVolumeLevel(float(db), None)

    def set_mute(self, on):
        self.vol.SetMute(1 if on else 0, None)


class SerialWorker(QThread):
    wave = Signal(int, int, int, int)
    level = Signal(int, int)
    stat = Signal(int, int, int, int)
    failed = Signal(str)

    def __init__(self, port, parent=None):
        super().__init__(parent)
        self.port = port
        self._run = True
        self._db = 0
        self._mute = 0

    def stop(self):
        self._run = False
        self.wait(800)

    def run(self):
        try:
            ser = serial.Serial(self.port, 115200, bytesize=8, parity="N", stopbits=1, timeout=0.05)
        except Exception as exc:  # noqa: BLE001
            self.failed.emit(f"打开 {self.port} 失败：{exc}")
            return
        buf = ""
        try:
            while self._run:
                data = ser.read(512)
                if not data:
                    continue
                buf += data.decode("utf-8", "replace")
                while "\n" in buf:
                    line, buf = buf.split("\n", 1)
                    self._line(line.strip())
        except Exception as exc:  # noqa: BLE001
            self.failed.emit(f"串口读取异常：{exc}")
        finally:
            try:
                ser.close()
            except Exception:  # noqa: BLE001
                pass

    def _line(self, line):
        if line.startswith("V,"):
            try:
                a, b, c, d = (int(x) for x in line[2:].split(",")[:4])
            except ValueError:
                return
            self.wave.emit(a, b, c, d)
            return
        if line.startswith("LVL,db,"):
            try:
                self._db = int(line.split(",")[2])
            except ValueError:
                return
            self.level.emit(self._db, self._mute)
            return
        if line.startswith("LVL,mute,"):
            try:
                self._mute = int(line.split(",")[2])
            except ValueError:
                return
            self.level.emit(self._db, self._mute)
            return
        if line.startswith("STAT,") and ",LVL," in line:
            head, tail = line.split(",LVL,", 1)
            try:
                cols = [int(x) for x in head[5:].split(",")[:6]]
                db_s, mute_s, out_rms = (int(x) for x in tail.split(",")[:3])
            except ValueError:
                return
            self._db, self._mute = db_s, mute_s
            self.stat.emit(cols[2], cols[5], out_rms, mute_s)
            self.level.emit(db_s, mute_s)


class StreamHold(QThread):
    """Keep the USB mic open so the board actually captures."""

    status = Signal(str)

    def __init__(self, parent=None):
        super().__init__(parent)
        self._run = True

    def stop(self):
        self._run = False
        self.wait(1500)

    def run(self):
        dev = None
        apis = sd.query_hostapis()
        for i, d in enumerate(sd.query_devices()):
            api = apis[d["hostapi"]]["name"]
            if d["max_input_channels"] > 0 and "NUCLEO" in d["name"] and api == "Windows WASAPI":
                dev = i
                break
        if dev is None:
            self.status.emit("没找到 NUCLEO 麦克风")
            return
        sr = int(sd.query_devices(dev)["default_samplerate"])

        def cb(indata, frames, time_info, status):
            return

        try:
            with sd.InputStream(device=dev, channels=1, samplerate=sr, dtype="int16", callback=cb):
                self.status.emit(f"USB 已开流 {sr} Hz")
                while self._run:
                    self.msleep(80)
        except Exception as exc:  # noqa: BLE001
            self.status.emit(f"USB 开流失败：{exc}")


class DualWave(QWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.data = deque(maxlen=240)
        self.setMinimumHeight(280)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Expanding)

    def append(self, rmin, rmax, omin, omax):
        self.data.append((rmin, rmax, omin, omax))
        self.update()

    def clear(self):
        self.data.clear()
        self.update()

    def paintEvent(self, _event):
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing, False)
        w, h = self.width(), self.height()
        p.fillRect(0, 0, w, h, QColor(PANEL))
        p.setFont(QFont("Microsoft YaHei UI", 9))
        if not self.data:
            p.setPen(QPen(QColor(MUTED)))
            p.drawText(self.rect(), Qt.AlignmentFlag.AlignCenter, "等待波形… 点“开始”后对着麦克风说话")
            return
        peak = 1
        for rmin, rmax, _omin, _omax in self.data:
            peak = max(peak, abs(rmin), abs(rmax))
        scale = max(4000, int(peak * 1.25))
        gap = 28
        lane_h = (h - gap) // 2
        self._lane(p, 0, lane_h, scale, 0, BLUE, "0 dB 参考")
        self._lane(p, lane_h + gap, h, scale, 2, WAVE, "USB 送出    静音为平线，−6 dB 约为参考幅度的一半")
        p.setPen(QPen(QColor(MUTED)))
        p.drawText(w - 120, 18, f"满刻度 ±{scale}")

    def _lane(self, p, top, bottom, scale, pair, color, title):
        mid = (top + bottom) // 2
        p.setPen(QPen(QColor(GRID), 1))
        span = bottom - top
        for frac in (0.25, 0.5, 0.75):
            p.drawLine(0, int(top + span * frac), self.width(), int(top + span * frac))
        p.setPen(QPen(QColor(MUTED)))
        p.drawText(10, top + 16, title)
        amp = (bottom - top) / 2 - 18
        amp = amp / scale
        n = self.data.maxlen or 240
        step = self.width() / n
        for i, item in enumerate(self.data):
            a, b = item[pair], item[pair + 1]
            x = i * step + step / 2
            ya = mid - a * amp
            yb = mid - b * amp
            if abs(yb - ya) < 1.0:
                yb = ya + 1.0
            ink = RED if pair == 2 and a == 0 and b == 0 else color
            p.setPen(QPen(QColor(ink), max(1.0, step * 0.7)))
            p.drawLine(int(x), int(ya), int(x), int(yb))


class HistoryWidget(QWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.values = deque(maxlen=120)
        self.setMinimumHeight(90)

    def append(self, v):
        self.values.append(v)
        self.update()

    def clear(self):
        self.values.clear()
        self.update()

    def paintEvent(self, _event):
        p = QPainter(self)
        w, h = self.width(), self.height()
        p.fillRect(0, 0, w, h, QColor(PANEL))
        p.setFont(QFont("Microsoft YaHei UI", 9))
        p.setPen(QPen(QColor(MUTED)))
        if not self.values:
            p.drawText(self.rect(), Qt.AlignmentFlag.AlignCenter, "USB 送出 RMS，每秒一根")
            return
        vals = list(self.values)
        top = max(max(vals), 400) * 1.15
        base = h - 8
        p.drawText(10, 16, f"USB RMS 最高 {max(vals):,}    红=静音")
        bw = w / max(len(vals), 40)
        for i, v in enumerate(vals):
            x = int(i * bw + 1)
            y = int(base - (v / top) * (base - 22))
            p.fillRect(x, y, max(int(bw) - 3, 1), max(base - y, 1), QColor(RED if v == 0 else WAVE))


class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("NUCLEO-H533RE  静音与音量")
        self.resize(1080, 780)
        self.worker = None
        self.stream = None
        self.host = HostLevel()
        self.running = False
        self.dragging = False
        self.rows = []
        self.t0 = None
        self.board_db = None
        self.board_mute = None
        self._build()
        self.poll = QTimer(self)
        self.poll.timeout.connect(self.poll_host)

    def _lbl(self, text, color=MUTED, size=10, bold=False):
        w = QLabel(text)
        weight = "600" if bold else "400"
        w.setStyleSheet(f"color:{color}; font-family:'Microsoft YaHei UI'; font-size:{size}pt; font-weight:{weight};")
        return w

    def _build(self):
        root = QWidget()
        self.setCentralWidget(root)
        lay = QVBoxLayout(root)
        lay.setContentsMargins(16, 14, 16, 12)
        lay.setSpacing(8)

        lay.addWidget(self._lbl("NUCLEO-H533RE    任务 07    静音与音量", FG, 13, True))
        top = QHBoxLayout()
        top.addWidget(self._lbl("端口"))
        self.port_edit = QLineEdit("COM7")
        self.port_edit.setFixedWidth(76)
        top.addWidget(self.port_edit)
        top.addWidget(self._lbl("115200 · 8N1"))
        self.btn = QPushButton("开始")
        self.btn.setObjectName("startBtn")
        self.btn.clicked.connect(self.toggle)
        top.addWidget(self.btn)
        clear = QPushButton("清除")
        clear.clicked.connect(self.clear)
        top.addWidget(clear)
        save = QPushButton("保存 CSV")
        save.clicked.connect(self.save_csv)
        top.addWidget(save)
        top.addStretch(1)
        self.status = self._lbl("未连接")
        top.addWidget(self.status)
        lay.addLayout(top)

        ctrl = QHBoxLayout()
        ctrl.addWidget(self._lbl("音量", FG, 11, True))
        self.slider = QSlider(Qt.Orientation.Horizontal)
        self.slider.setRange(-48, 0)
        self.slider.setValue(0)
        self.slider.setSingleStep(1)
        self.slider.setPageStep(6)
        self.slider.setEnabled(False)
        self.slider.valueChanged.connect(self.on_slide)
        self.slider.sliderPressed.connect(lambda: setattr(self, "dragging", True))
        self.slider.sliderReleased.connect(self.on_slide_release)
        ctrl.addWidget(self.slider, 1)
        self.db_big = QLabel("0 dB")
        self.db_big.setFixedWidth(90)
        self.db_big.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
        self.db_big.setStyleSheet(f"color:{FG}; font-family:Consolas; font-size:18pt; font-weight:700;")
        ctrl.addWidget(self.db_big)
        self.mute_btn = QPushButton("静音")
        self.mute_btn.setObjectName("muteBtn")
        self.mute_btn.setCheckable(True)
        self.mute_btn.setEnabled(False)
        self.mute_btn.toggled.connect(self.on_mute)
        ctrl.addWidget(self.mute_btn)
        lay.addLayout(ctrl)

        self.confirm = self._lbl("板子还没有回报音量", MUTED, 10)
        lay.addWidget(self.confirm)

        self.wave = DualWave()
        lay.addWidget(self.wave, 3)

        grid = QGridLayout()
        grid.setSpacing(6)
        self.cards = {}
        for i, (key, title) in enumerate((
            ("board", "板子音量"), ("mute", "静音"), ("out", "USB RMS"),
            ("raw", "麦 RMS"), ("rate", "采样率 Hz"), ("flow", "开流"),
        )):
            card = QFrame()
            card.setObjectName("card")
            v = QVBoxLayout(card)
            v.setContentsMargins(10, 5, 10, 6)
            v.addWidget(self._lbl(title, MUTED, 9))
            val = QLabel("--")
            val.setStyleSheet(f"color:{FG}; font-family:Consolas; font-size:14pt; font-weight:700;")
            v.addWidget(val)
            self.cards[key] = val
            grid.addWidget(card, 0, i)
        lay.addLayout(grid)

        lay.addWidget(self._lbl("USB 送出 RMS（每秒）", MUTED, 9))
        self.hist = HistoryWidget()
        lay.addWidget(self.hist, 1)
        lay.addWidget(self._lbl("先停掉 Serial Monitor 再点开始。滑块最右是 0 dB，每格 1 dB，最左 −48 dB。", MUTED, 9))

    def toggle(self):
        self.stop() if self.running else self.start()

    def start(self):
        if not self.host.vol and not self.host.open():
            self._set_status("Windows 里没有 NUCLEO 麦克风", WARN)
            return
        try:
            db, mute = self.host.read()
        except Exception as exc:  # noqa: BLE001
            self._set_status(f"读音量失败：{exc}", WARN)
            return
        self._show_host(db, mute, send=False)
        port = self.port_edit.text().strip() or "COM7"
        self.worker = SerialWorker(port, self)
        self.worker.wave.connect(self.on_wave)
        self.worker.level.connect(self.on_level)
        self.worker.stat.connect(self.on_stat)
        self.worker.failed.connect(self.on_failed)
        self.stream = StreamHold(self)
        self.stream.status.connect(self.on_stream)
        self.t0 = time.time()
        self.running = True
        self.btn.setText("停止")
        self.btn.setObjectName("stopBtn")
        self.setStyleSheet(DARK_QSS)
        self.slider.setEnabled(True)
        self.mute_btn.setEnabled(True)
        self._set_status(f"{port} 连接中", WAVE)
        self.worker.start()
        self.stream.start()
        self.poll.start(400)

    def stop(self):
        self.poll.stop()
        self.running = False
        self.dragging = False
        if self.worker is not None:
            self.worker.stop()
            self.worker.deleteLater()
            self.worker = None
        if self.stream is not None:
            self.stream.stop()
            self.stream.deleteLater()
            self.stream = None
        self.btn.setText("开始")
        self.btn.setObjectName("startBtn")
        self.setStyleSheet(DARK_QSS)
        self.slider.setEnabled(False)
        self.mute_btn.setEnabled(False)
        self._set_status("已停止", MUTED)

    def on_failed(self, msg):
        self.stop()
        self._set_status(msg, WARN)

    def on_stream(self, msg):
        self.cards["flow"].setText("是" if msg.startswith("USB 已开流") else "否")
        if self.running:
            self._set_status(msg, WAVE if msg.startswith("USB") else WARN)

    def on_slide(self, value):
        self.db_big.setText(f"{value} dB")

    def on_slide_release(self):
        self.dragging = False
        if not self.running or self.host.vol is None:
            return
        db = self.slider.value()
        try:
            self.host.set_db(db)
        except Exception as exc:  # noqa: BLE001
            self._set_status(f"设置音量失败：{exc}", WARN)
            return
        self.mute_btn.blockSignals(True)
        self.mute_btn.setChecked(False)
        self.mute_btn.setText("静音")
        self.mute_btn.blockSignals(False)
        self._note(db, False)

    def on_mute(self, on):
        if not self.running or self.host.vol is None:
            return
        self.mute_btn.setText("已静音" if on else "静音")
        try:
            self.host.set_mute(on)
        except Exception as exc:  # noqa: BLE001
            self._set_status(f"设置静音失败：{exc}", WARN)

    def poll_host(self):
        if not self.running or self.dragging or self.host.vol is None:
            return
        try:
            db, mute = self.host.read()
        except Exception:  # noqa: BLE001
            return
        if db != self.slider.value() or mute != self.mute_btn.isChecked():
            self._show_host(db, mute, send=False)

    def _show_host(self, db, mute, send):
        self.slider.blockSignals(True)
        self.slider.setValue(db)
        self.slider.blockSignals(False)
        self.db_big.setText(f"{db} dB")
        self.mute_btn.blockSignals(True)
        self.mute_btn.setChecked(mute)
        self.mute_btn.setText("已静音" if mute else "静音")
        self.mute_btn.blockSignals(False)
        if send and self.host.vol is not None:
            if mute:
                self.host.set_mute(True)
            else:
                self.host.set_db(db)

    def on_wave(self, rmin, rmax, omin, omax):
        self.wave.append(rmin, rmax, omin, omax)
        if self.t0:
            self.rows.append((round(time.time() - self.t0, 3), "V", rmin, rmax, omin, omax))

    def on_level(self, db, mute):
        self.board_db = db
        self.board_mute = mute
        self.cards["board"].setText(f"{db} dB")
        self.cards["mute"].setText("是" if mute else "否")
        self._note(db, bool(mute))
        if self.t0:
            self.rows.append((round(time.time() - self.t0, 3), "LVL", db, mute))

    def _note(self, db, mute):
        if mute:
            self.confirm.setText(f"板子已静音，音量仍记着 {db} dB")
            self.confirm.setStyleSheet(f"color:{RED}; font-family:'Microsoft YaHei UI'; font-size:10pt;")
        else:
            same = self.slider.value() == db
            word = "一致" if same else "等待对齐"
            self.confirm.setText(f"板子 {db} dB，和滑块{word}")
            color = WAVE if same else WARN
            self.confirm.setStyleSheet(f"color:{color}; font-family:'Microsoft YaHei UI'; font-size:10pt;")

    def on_stat(self, rate, raw_rms, out_rms, mute):
        self.cards["rate"].setText(f"{rate:,}")
        self.cards["raw"].setText(f"{raw_rms:,}")
        self.cards["out"].setText(f"{out_rms:,}")
        self.hist.append(out_rms)
        if out_rms > 0:
            db = 20.0 * math.log10(out_rms / 32768.0)
            self.cards["out"].setToolTip(f"{db:.1f} dBFS")
        if self.t0:
            self.rows.append((round(time.time() - self.t0, 3), "STAT", rate, raw_rms, out_rms, mute))

    def clear(self):
        self.wave.clear()
        self.hist.clear()
        self.rows.clear()

    def save_csv(self):
        OUT_DIR.mkdir(parents=True, exist_ok=True)
        path = OUT_DIR / time.strftime("A3_viewer_%Y%m%d_%H%M%S.csv")
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write("elapsed_s,type,a,b,c,d\n")
            for row in self.rows:
                f.write(",".join(str(x) for x in row) + "\n")
        self._set_status(f"已保存 {path.name}", WAVE)

    def _set_status(self, text, color):
        self.status.setText(text)
        self.status.setStyleSheet(f"color:{color}; font-family:'Microsoft YaHei UI'; font-size:10pt;")

    def closeEvent(self, event):
        self.stop()
        super().closeEvent(event)


def main():
    comtypes.CoInitialize()
    app = QApplication(sys.argv)
    app.setStyleSheet(DARK_QSS)
    win = MainWindow()
    win.show()
    if "--autostart" in sys.argv:
        QTimer.singleShot(400, win.start)
    if "--shot" in sys.argv:
        def shoot():
            path = OUT_DIR / "A3_viewer.png"
            OUT_DIR.mkdir(parents=True, exist_ok=True)
            win.grab().save(str(path))
            print(f"shot {path}", flush=True)
            app.quit()
        QTimer.singleShot(8000, shoot)
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
