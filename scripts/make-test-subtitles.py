#!/usr/bin/env python3
"""Builds subtitle test files for TPlayer.

    scripts/make-test-subtitles.py OUT_DIR VIDEO_1080P60 VIDEO_720P30

Writes into OUT_DIR:
  movie.mp4         copy of VIDEO_1080P60 (external subtitles are named after it)
  movie.ko.srt      UTF-8 SubRip with styling tags, a 2-frame cue (frames 361-362 at 60 fps), long line
  movie.smi         SAMI in CP949 (typical Korean subtitle file)
  movie.fr.srt      SubRip in Windows-1252
  movie.pgs.sup     Blu-ray PGS bitmaps (1920x1080 canvas)
  embedded.mkv      VIDEO_720P30 + SubRip (eng) + ASS (kor, default, styled) + PGS
  embedded.mp4      VIDEO_720P30 + mov_text
Needs ffmpeg and Pillow.
"""
import os
import shutil
import struct
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

out, v1080, v720 = sys.argv[1], sys.argv[2], sys.argv[3]
os.makedirs(out, exist_ok=True)
P = lambda n: os.path.join(out, n)

SRT_KO = """1
00:00:01,000 --> 00:00:02,500
첫 번째 자막입니다 (frames 60–149)

2
00:00:03,000 --> 00:00:05,000
<i>기울임</i> 그리고 <b>굵게</b>
두 번째 줄 — English line

3
00:00:06,016 --> 00:00:06,050
짧은 자막: 2프레임 (361–362)

4
00:00:08,000 --> 00:00:12,000
<font color="#ffff00">노란색 긴 자막 — 긴 문장이 화면 너비를 넘으면 자동으로 줄바꿈되어야 합니다. Long lines should wrap automatically.</font>
"""

SRT_EN = """1
00:00:01,000 --> 00:00:03,000
English SubRip track

2
00:00:04,000 --> 00:00:06,000
Second English line
"""

SRT_FR = """1
00:00:01,000 --> 00:00:03,000
Ça c'est très bien — élève à l'école

2
00:00:04,000 --> 00:00:06,000
Deuxième réplique
"""

SMI = """<SAMI>
<HEAD><TITLE>test</TITLE>
<STYLE TYPE="text/css"><!--
P { margin-left:8pt; margin-right:8pt; text-align:center; font-size:20pt; font-family:굴림; color:white; }
.KRCC { Name:한국어; lang:ko-KR; SAMIType:CC; }
--></STYLE></HEAD>
<BODY>
<SYNC Start=1000><P Class=KRCC>SMI 첫 자막 (CP949)
<SYNC Start=2500><P Class=KRCC>&nbsp;
<SYNC Start=4000><P Class=KRCC>SMI 두 번째<br>두 줄짜리 자막
<SYNC Start=6000><P Class=KRCC>&nbsp;
</BODY>
</SAMI>
"""

ASS = r"""[Script Info]
ScriptType: v4.00+
PlayResX: 1280
PlayResY: 720

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Arial,48,&H00FFFFFF,&H000000FF,&H00000000,&H64000000,0,0,0,0,100,100,0,0,1,2.5,1,2,20,20,30,1
Style: Sign,Georgia,40,&H0000FFFF,&H000000FF,&H00400000,&H00000000,1,0,0,0,100,100,0,0,1,3,0,8,20,20,20,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
Dialogue: 0,0:00:01.00,0:00:04.00,Default,,0,0,0,,ASS 기본 스타일 대사
Dialogue: 0,0:00:02.00,0:00:06.00,Sign,,0,0,0,,{\pos(640,100)}화면 위 표지판 (Sign)
Dialogue: 0,0:00:05.00,0:00:08.00,Default,,0,0,0,,{\fad(300,300)}{\c&H00FF00&}페이드 인/아웃 녹색
Dialogue: 0,0:00:09.00,0:00:12.00,Default,,0,0,0,,{\k50}카{\k50}라{\k50}오{\k50}케
"""


def write(name, text, enc="utf-8"):
    with open(P(name), "wb") as f:
        f.write(text.encode(enc))


# ---- PGS ------------------------------------------------------------------------------------------

def seg(pts, typ, data):
    return b"PG" + struct.pack(">IIBH", pts, 0, typ, len(data)) + data


def rle(rows, w):
    o = bytearray()
    for row in rows:
        x = 0
        while x < w:
            c, n = row[x], 1
            while x + n < w and row[x + n] == c and n < 16383:
                n += 1
            if c != 0 and n <= 2:
                o += bytes([c]) * n
            elif c == 0:
                o += bytes([0, n]) if n < 64 else bytes([0, 0x40 | (n >> 8), n & 255])
            else:
                o += bytes([0, 0x80 | n, c]) if n < 64 else bytes([0, 0xC0 | (n >> 8), n & 255, c])
            x += n
        o += b"\x00\x00"
    return bytes(o)


FONT = "/System/Library/Fonts/AppleSDGothicNeo.ttc"


def text_bitmap(text):
    font = ImageFont.truetype(FONT, 64)
    tmp = ImageDraw.Draw(Image.new("RGBA", (10, 10)))
    l, t, r, b = tmp.multiline_textbbox((0, 0), text, font=font, stroke_width=4, align="center")
    l, t, r, b = int(l), int(t), int(r + 0.999), int(b + 0.999)
    w, h = r - l + 8, b - t + 8
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(im).multiline_text((4 - l, 4 - t), text, font=font, fill=(255, 255, 255, 255),
                                      stroke_width=4, stroke_fill=(0, 0, 0, 255), align="center")
    # Palette: 0 transparent, then 4 grey levels x 15 alpha levels.
    pal = [(0, 16, 128, 128, 0)]
    for g in range(4):
        for a in range(1, 16):
            pal.append((len(pal), 16 + round(g * 85 * 219 / 255), 128, 128, a * 17))
    px = im.load()
    rows = []
    for y in range(h):
        row = []
        for x in range(w):
            r_, g_, b_, a_ = px[x, y]
            q = round(a_ / 17)
            row.append(0 if q == 0 else 1 + round(r_ / 85) * 15 + (q - 1))
        rows.append(row)
    return w, h, pal, rows


def pgs(cues, cw=1920, ch=1080):
    data = b""
    comp = 0
    for start, end, text in cues:
        w, h, pal, rows = text_bitmap(text)
        x, y = (cw - w) // 2, ch - h - 60
        pts = int(start * 90000)
        pcs = struct.pack(">HHBHBBBB", cw, ch, 0x10, comp, 0x80, 0, 0, 1) + struct.pack(">HBBHH", 0, 0, 0, x, y)
        wds = struct.pack(">B", 1) + struct.pack(">BHHHH", 0, x, y, w, h)
        pds = struct.pack(">BB", 0, 0) + b"".join(struct.pack(">BBBBB", *e) for e in pal)
        r = rle(rows, w)
        ods = struct.pack(">HBB", 0, 0, 0xC0) + (len(r) + 4).to_bytes(3, "big") + struct.pack(">HH", w, h) + r
        data += seg(pts, 0x16, pcs) + seg(pts, 0x17, wds) + seg(pts, 0x14, pds) + seg(pts, 0x15, ods) + seg(pts, 0x80, b"")
        comp += 1
        pts = int(end * 90000)
        pcs = struct.pack(">HHBHBBBB", cw, ch, 0x10, comp, 0x00, 0, 0, 0)
        data += seg(pts, 0x16, pcs) + seg(pts, 0x17, wds) + seg(pts, 0x80, b"")
        comp += 1
    return data


write("movie.ko.srt", SRT_KO)
write("movie.fr.srt", SRT_FR, "cp1252")
write("movie.smi", SMI, "cp949")
write("en.srt", SRT_EN)
write("styled.ass", ASS)
with open(P("movie.pgs.sup"), "wb") as f:
    f.write(pgs([(1.5, 3.0, "PGS 비트맵 자막 1"), (4.0, 6.0, "PGS cue 2\n두 줄")]))
shutil.copyfile(v1080, P("movie.mp4"))

ff = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y"]
subprocess.run(ff + ["-copyts", "-i", v720, "-i", P("en.srt"), "-i", P("styled.ass"), "-i", P("movie.pgs.sup"),
                     "-map", "0:v", "-map", "1", "-map", "2", "-map", "3", "-c", "copy",
                     "-metadata:s:s:0", "language=eng", "-metadata:s:s:1", "language=kor",
                     "-metadata:s:s:1", "title=Styled ASS", "-metadata:s:s:2", "language=kor",
                     "-disposition:s:0", "0", "-disposition:s:1", "default", "-disposition:s:2", "0",
                     P("embedded.mkv")], check=True)
subprocess.run(ff + ["-i", v720, "-i", P("en.srt"), "-map", "0:v", "-map", "1", "-c:v", "copy", "-c:s", "mov_text",
                     "-metadata:s:s:0", "language=eng", P("embedded.mp4")], check=True)
os.remove(P("en.srt"))
os.remove(P("styled.ass"))
print("wrote", sorted(os.listdir(out)))
