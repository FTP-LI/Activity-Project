"""B2 麦克风上位机（Qt 6 / PySide6）— 实时波形 + dBFS 电平 + 统计 + RMS 历史.

数据来源：任务 02 固件经 COM7 115200 8N1 输出的文本行
  V,<min>,<max>     每 24 ms 一个包络点（PCM16，4 个半区 384 样本，约 41.7 行/秒）
  STAT,...          每秒一行统计：t_ms,samples,rate_hz,peak_pos,peak_neg,rms_raw,halves,fulls,overrun,dma_err
运行：直接运行本文件，或在工程根目录的 VS Code 任务“上位机: 麦克风波形观察 (Qt)”启动。
依赖：Python 3.12 + PySide6 + pyserial（本机已装）。
"""
import codecs
import math
import os
import sys
import time
from collections import deque
from pathlib import Path

import serial
from PySide6.QtCore import Qt, QThread, QTimer, Signal
from PySide6.QtGui import QColor, QFont, QPainter, QPen
from PySide6.QtWidgets import (
    QApplication, QFrame, QGridLayout, QHBoxLayout, QLabel, QLineEdit, QMainWindow,
    QPushButton, QSizePolicy, QVBoxLayout, QWidget,
)

def _project_root():
    base = Path(sys.executable if getattr(sys, "frozen", False) else __file__).resolve()
    try:
        return base.parents[3]
    except IndexError:
        return base.parent


ROOT = _project_root()
OUT_DIR = ROOT / "安装记录" / "B2_测试"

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

STAT_COLS = ["t_ms", "samples", "rate_hz", "peak_pos", "peak_neg", "rms_raw", "halves", "fulls", "overrun", "dma_err"]
CARD_DEFS = [("rate_hz", "采样率 Hz"), ("samples", "每秒样本"), ("rms_raw", "RMS (raw24)"),
             ("peak_pos", "正向峰值"), ("peak_neg", "负向峰值"), ("overrun", "半区丢失 overrun"),
             ("dma_err", "DMA 错误"), ("halves", "半满计数"), ("fulls", "全满计数")]

DARK_QSS = f"""
QMainWindow, QWidget {{ background: {BG}; color: {FG}; }}
QLabel {{ color: {FG}; }}
QLineEdit {{ background: {PANEL}; color: {FG}; border: 1px solid {BORDER}; border-radius: 0; padding: 4px 8px; font-family: Consolas; }}
QPushButton {{ background: {PANEL}; color: {FG}; border: 1px solid {BORDER}; border-radius: 0; padding: 6px 16px; }}
QPushButton:hover {{ border-color: {WAVE}; }}
QPushButton#startBtn {{ background: {GREEN}; border: 1px solid {BLUE}; color: {FG}; font-weight: 600; }}
QPushButton#stopBtn {{ background: #3a2428; border: 1px solid {RED}; color: {FG}; font-weight: 600; }}
QFrame#card {{ background: {PANEL}; border: 1px solid {BORDER}; border-left: 2px solid {BLUE}; border-radius: 0; }}
"""


class SerialWorker(QThread):
    wave = Signal(int, int)
    stat = Signal(list)
    failed = Signal(str)

    def __init__(self, port: str, parent=None):
        super().__init__(parent)
        self.port = port
        self._run = True

    def stop(self):
        self._run = False
        self.wait(600)

    def run(self):
        try:
            ser = serial.Serial(self.port, 115200, bytesize=8, parity="N", stopbits=1, timeout=0.05)
        except Exception as exc:  # noqa: BLE001
            self.failed.emit(f"打开 {self.port} 失败：{exc}")
            return
        dec = codecs.getincrementaldecoder("utf-8")("replace")
        buf = ""
        try:
            while self._run:
                data = ser.read(512)
                if not data:
                    continue
                buf += dec.decode(data)
                while "\n" in buf:
                    line, buf = buf.split("\n", 1)
                    line = line.strip()
                    if line.startswith("V,"):
                        try:
                            a, b = line[2:].split(",")[:2]
                            self.wave.emit(int(a), int(b))
                        except ValueError:
                            pass
                    elif line.startswith("STAT,"):
                        parts = line[5:].split(",")
                        if len(parts) >= len(STAT_COLS):
                            try:
                                self.stat.emit([int(x) for x in parts[:len(STAT_COLS)]])
                            except ValueError:
                                pass
        except Exception as exc:  # noqa: BLE001
            self.failed.emit(f"串口读取异常：{exc}")
        finally:
            try:
                ser.close()
            except Exception:  # noqa: BLE001
                pass


class WaveformWidget(QWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.data = deque(maxlen=210)
        self.setMinimumHeight(250)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Expanding)

    def append(self, a: int, b: int):
        self.data.append((a, b))
        self.update()

    def clear(self):
        self.data.clear()
        self.update()

    def paintEvent(self, _event):
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing, False)
        w, h = self.width(), self.height()
        p.fillRect(0, 0, w, h, QColor(PANEL))
        mid = h // 2
        p.setPen(QPen(QColor(GRID), 1))
        for frac in (0.25, 0.5, 0.75):
            y = int(h * frac)
            p.drawLine(0, y, w, y)
        p.setPen(QPen(QColor(MUTED)))
        p.setFont(QFont("Microsoft YaHei UI", 9))
        p.drawText(10, 18, "左声道包络    24 ms    PCM16")
        if not self.data:
            p.setFont(QFont("Microsoft YaHei UI", 11))
            p.drawText(self.rect(), Qt.AlignmentFlag.AlignCenter, "等待数据。连接后开始采集。")
            return
        top = max(max(abs(a), abs(b)) for a, b in self.data)
        scale = max(128, int(top * 1.15))
        p.drawText(w - 110, 18, f"满刻度 ±{scale}")
        n = self.data.maxlen or 210
        step = w / n
        amp = (h / 2 - 14) / scale
        pen = QPen(QColor(WAVE), max(1.0, step * 0.72))
        p.setPen(pen)
        for i, (a, b) in enumerate(self.data):
            x = i * step + step / 2
            ya = mid - a * amp
            yb = mid - b * amp
            if abs(yb - ya) < 1.0:
                yb = ya + 1.0
            p.drawLine(int(x), int(ya), int(x), int(yb))


class RmsMeter(QWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.db = None
        self.setMinimumHeight(50)
        self.setMaximumHeight(56)

    def set_db(self, db):
        self.db = db
        self.update()

    def paintEvent(self, _event):
        p = QPainter(self)
        w, h = self.width(), self.height()
        p.fillRect(0, 0, w, h, QColor(PANEL))
        p.setFont(QFont("Consolas", 8))
        for d in (-90, -75, -60, -45, -30, -15, 0):
            x = int((d + 90) / 90.0 * (w - 2) + 1)
            p.setPen(QPen(QColor(GRID), 1))
            p.drawLine(x, 6, x, h - 18)
            p.setPen(QPen(QColor(MUTED)))
            p.drawText(x - 9, h - 5, str(d))
        if self.db is not None:
            frac = max(0.0, min(1.0, (self.db + 90.0) / 90.0))
            p.fillRect(1, 8, int(frac * (w - 2)), h - 26, QColor(WAVE))


class HistoryWidget(QWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.values = deque(maxlen=180)
        self.setMinimumHeight(110)

    def append(self, v: int):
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
            p.drawText(self.rect(), Qt.AlignmentFlag.AlignCenter, "RMS 历史等待数据（每秒一个点）")
            return
        vals = list(self.values)
        top = max(max(vals), 8000) * 1.15
        base = h - 16
        p.drawText(10, 16, f"RMS raw24    峰值 {max(vals):,}    浅色为说话（≥10000）")
        bw = w / max(len(vals), 60)
        for i, v in enumerate(vals):
            x = int(i * bw + 1)
            y = int(base - (v / top) * (base - 22))
            p.fillRect(x, y, max(int(bw) - 3, 1), base - y, QColor(WAVE if v >= 10000 else BLUE))


class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("NUCLEO-H533RE  连续采样")
        self.resize(1060, 740)
        self.worker = None
        self.running = False
        self.rows = []
        self.t0 = None
        self.stat = None
        self.save_n = 0
        self._build_ui()

    def _build_ui(self):
        root = QWidget()
        self.setCentralWidget(root)
        lay = QVBoxLayout(root)
        lay.setContentsMargins(16, 14, 16, 12)
        lay.setSpacing(8)

        def lbl(text, color=MUTED, size=10, fam="Microsoft YaHei UI"):
            l = QLabel(text)
            l.setStyleSheet(f"color:{color}; font-family:'{fam}'; font-size:{size}pt;")
            return l
        title = lbl("NUCLEO-H533RE    任务 02    连续采样", FG, 13)
        title.setStyleSheet(f"color:{FG}; font-family:'Microsoft YaHei UI'; font-size:13pt; font-weight:600;")
        lay.addWidget(title)
        top = QHBoxLayout()
        top.addWidget(lbl("端口"))
        self.port_edit = QLineEdit("COM7")
        self.port_edit.setFixedWidth(76)
        top.addWidget(self.port_edit)
        top.addWidget(lbl("波特率 115200 · 8N1"))
        top.addSpacing(8)
        self.btn_toggle = QPushButton("开始")
        self.btn_toggle.setObjectName("startBtn")
        self.btn_toggle.clicked.connect(self.toggle)
        top.addWidget(self.btn_toggle)
        self.btn_clear = QPushButton("清除")
        self.btn_clear.clicked.connect(self.clear)
        top.addWidget(self.btn_clear)
        self.btn_save = QPushButton("保存 CSV")
        self.btn_save.clicked.connect(self.save_csv)
        top.addWidget(self.btn_save)
        top.addStretch(1)
        self.status_lbl = lbl("未连接")
        top.addWidget(self.status_lbl)
        lay.addLayout(top)

        self.wave = WaveformWidget()
        lay.addWidget(self.wave, 3)

        rms_row = QHBoxLayout()
        self.meter = RmsMeter()
        rms_row.addWidget(self.meter, 1)
        self.db_lbl = QLabel("-- dBFS")
        self.db_lbl.setStyleSheet(f"color:{FG}; font-family:Consolas; font-size:13pt; font-weight:bold;")
        self.db_lbl.setFixedWidth(120)
        self.db_lbl.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
        rms_row.addWidget(self.db_lbl)
        lay.addLayout(rms_row)

        grid = QGridLayout()
        grid.setSpacing(6)
        self.cards = {}
        for i, (key, title) in enumerate(CARD_DEFS):
            card = QFrame()
            card.setObjectName("card")
            v = QVBoxLayout(card)
            v.setContentsMargins(10, 5, 10, 6)
            v.setSpacing(1)
            v.addWidget(lbl(title, MUTED, 9))
            val = QLabel("--")
            val.setStyleSheet(f"color:{FG}; font-family:Consolas; font-size:12pt; font-weight:bold;")
            v.addWidget(val)
            self.cards[key] = val
            grid.addWidget(card, i // 5, i % 5)
            grid.setColumnStretch(i % 5, 1)
        lay.addLayout(grid)

        lay.addWidget(lbl("RMS 历史（每秒一个点）", MUTED, 9))
        self.hist = HistoryWidget()
        lay.addWidget(self.hist, 2)

        self.foot = lbl("提示：先停掉 Serial Monitor 面板（释放 COM7）；安静时 RMS≈5k、dBFS≈−65，说话升到 2~5 万、约 −48 dBFS", MUTED, 9)
        lay.addWidget(self.foot)

    # ---------------- actions ----------------
    def toggle(self):
        if self.running:
            self.stop()
        else:
            self.start()

    def start(self):
        port = self.port_edit.text().strip() or "COM7"
        self.worker = SerialWorker(port, self)
        self.worker.wave.connect(self.on_wave)
        self.worker.stat.connect(self.on_stat)
        self.worker.failed.connect(self.on_failed)
        self.t0 = time.time()
        self.running = True
        self.btn_toggle.setText("停止")
        self.btn_toggle.setObjectName("stopBtn")
        self.btn_toggle.setStyleSheet("")
        self.setStyleSheet(DARK_QSS)
        self.status_lbl.setText(f"{port} 已连接")
        self.status_lbl.setStyleSheet(f"color:{WAVE}; font-family:'Microsoft YaHei UI'; font-size:10pt;")
        self.worker.start()

    def stop(self):
        self.running = False
        if self.worker is not None:
            self.worker.stop()
            self.worker.deleteLater()
            self.worker = None
        self.btn_toggle.setText("开始")
        self.btn_toggle.setObjectName("startBtn")
        self.btn_toggle.setStyleSheet("")
        self.setStyleSheet(DARK_QSS)
        self.status_lbl.setText("已停止")
        self.status_lbl.setStyleSheet(f"color:{MUTED}; font-family:'Microsoft YaHei UI'; font-size:10pt;")

    def on_failed(self, msg):
        self.status_lbl.setText(msg)
        self.status_lbl.setStyleSheet(f"color:{WARN}; font-family:'Microsoft YaHei UI'; font-size:10pt;")
        self.stop()
        self.status_lbl.setText(msg)

    def on_wave(self, a, b):
        self.wave.append(a, b)
        el = round(time.time() - self.t0, 3) if self.t0 else 0
        self.rows.append((el, "V", a, b))

    def on_stat(self, vals):
        self.stat = vals
        self.rows.append((round(time.time() - self.t0, 3), "STAT", *vals))
        rms = vals[STAT_COLS.index("rms_raw")]
        db = 20.0 * math.log10(rms / 8388608.0) if rms > 0 else -120.0
        self.meter.set_db(db)
        self.db_lbl.setText(f"{db:5.1f} dBFS")
        for k, lbl_widget in self.cards.items():
            lbl_widget.setText(f"{vals[STAT_COLS.index(k)]:,}")
        self.hist.append(rms)

    def clear(self):
        self.wave.clear()
        self.hist.clear()
        self.rows.clear()
        self.meter.set_db(None)
        self.db_lbl.setText("-- dBFS")
        for w in self.cards.values():
            w.setText("--")

    def save_csv(self):
        OUT_DIR.mkdir(parents=True, exist_ok=True)
        path = OUT_DIR / time.strftime("B2_viewer_qt_%Y%m%d_%H%M%S.csv")
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write("elapsed_s,type,a,b,c,d,e,f,g,h,i,j\n")
            for r in self.rows:
                f.write(",".join(str(x) for x in r) + "\n")
        self.save_n += 1
        self.status_lbl.setText(f"已保存 {path.name}（{len(self.rows)} 行）")
        self.status_lbl.setStyleSheet(f"color:{WAVE}; font-family:'Microsoft YaHei UI'; font-size:10pt;")

    def closeEvent(self, event):
        self.stop()
        super().closeEvent(event)


def main():
    app = QApplication(sys.argv)
    app.setStyleSheet(DARK_QSS)
    win = MainWindow()
    win.show()
    if "--autostart" in sys.argv:
        QTimer.singleShot(300, win.start)
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
