#!/usr/bin/env python3
"""生成 MIDI 导入正例样本 tests/fixtures/twinkle.mid。

旋律为公有领域儿歌《小星星》（Ah! vous dirai-je, maman，约 1761 年），
由本脚本用音符表直接合成标准 MIDI 文件（SMF Format 0 / 1 轨 / 480 PPQ / 120 BPM），
不依赖任何第三方录音、采样或现成 MIDI 文件，可随仓库自由分发与复现。

用法：python tools/gen_midi_fixture.py [输出路径]
默认输出到 tests/fixtures/twinkle.mid（相对仓库根目录）。
"""
import os
import struct
import sys

PPQ = 480
TEMPO_US = 500000          # 120 BPM
LEAD_IN_TICKS = 1920       # 首音前空 2.0 秒（4 拍），用于覆盖 lead 计算
VEL_ON = 100
VEL_OFF = 64

C4, D4, E4, F4, G4, A4 = 60, 62, 64, 65, 67, 69

# (音高, 拍数)；拍数按 1/4 拍为单位：4 = 四分音符，8 = 二分音符
PHRASES = [
    [(C4, 4), (C4, 4), (G4, 4), (G4, 4), (A4, 4), (A4, 4), (G4, 8)],
    [(F4, 4), (F4, 4), (E4, 4), (E4, 4), (D4, 4), (D4, 4), (C4, 8)],
    [(G4, 4), (G4, 4), (F4, 4), (F4, 4), (E4, 4), (E4, 4), (D4, 8)],
    [(G4, 4), (G4, 4), (F4, 4), (F4, 4), (E4, 4), (E4, 4), (D4, 8)],
    [(C4, 4), (C4, 4), (G4, 4), (G4, 4), (A4, 4), (A4, 4), (G4, 8)],
    [(F4, 4), (F4, 4), (E4, 4), (E4, 4), (D4, 4), (D4, 4), (C4, 8)],
]


def vlq(value):
    buf = [value & 0x7F]
    value >>= 7
    while value:
        buf.append((value & 0x7F) | 0x80)
        value >>= 7
    return bytes(reversed(buf))


def build_track():
    events = []   # (tick, order, bytes)
    order = 0
    events.append((0, order, b"\xff\x51\x03" + struct.pack(">I", TEMPO_US)[1:])); order += 1
    # 4/4：每四分音符 24 clocks，每 MIDI 四分音符 8 个 32 分音符
    events.append((0, order, b"\xff\x58\x04\x04\x02\x18\x08")); order += 1
    events.append((0, order, b"\xc0\x00")); order += 1   # 音色 0：大钢琴

    tick = LEAD_IN_TICKS
    note_on = []
    note_off = []
    for phrase in PHRASES:
        for pitch, beats in phrase:
            dur = beats * PPQ // 4
            note_on.append((tick, 1, bytes([0x90, pitch, VEL_ON])))
            note_off.append((tick + dur, 2, bytes([0x80, pitch, VEL_OFF])))
            tick += dur
    events.extend(note_on)
    events.extend(note_off)
    # 同一 tick 先松后按；其余按写入顺序（meta/音色/按下顺序）
    events.sort(key=lambda e: (e[0], e[1]))
    events.append((tick, 3, b"\xff\x2f\x00"))

    track = bytearray()
    last = 0
    for t, _, data in events:
        track += vlq(t - last)
        track += data
        last = t
    return bytes(track)


def build_smf():
    track = build_track()
    header = b"MThd" + struct.pack(">IHHH", 6, 0, 1, PPQ)   # Format 0，1 轨
    return header + b"MTrk" + struct.pack(">I", len(track)) + track


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "tests", "fixtures", "twinkle.mid")
    data = build_smf()
    with open(out, "wb") as f:
        f.write(data)
    print("wrote %s (%d bytes)" % (out, len(data)))


if __name__ == "__main__":
    main()
