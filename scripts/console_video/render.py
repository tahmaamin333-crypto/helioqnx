import codecs, os, re, shutil, subprocess
from PIL import Image, ImageDraw, ImageFont
from term import Term, COLS, ROWS, DEFAULT_BG

FPS = 10
PAD = 16
FONT = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 18)
FONT_BIG = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 52)
FONT_MID = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 24)
CW = int(round(FONT.getlength("M")))
CH = 22
W = COLS * CW + 2 * PAD
H = ROWS * CH + 2 * PAD
CAPTION = "QNX 8.0 serial console recording - QEMU x86_64 - HelioQNX"
OUTDIR = "/tmp/vid/frames"
MP4 = "/downloads/helioqnx-demo.mp4"


def render_screen(term, path):
    img = Image.new("RGB", (W, H), DEFAULT_BG)
    d = ImageDraw.Draw(img)
    for y in range(ROWS):
        row = term.buf[y]
        x = 0
        while x < COLS:
            ch, fg, bg = row[x]
            run = x
            while run < COLS and row[run][1] == fg and row[run][2] == bg:
                run += 1
            if bg != DEFAULT_BG:
                d.rectangle([PAD + x * CW, PAD + y * CH,
                             PAD + run * CW - 1, PAD + (y + 1) * CH - 1], fill=bg)
            text = "".join(c[0] for c in row[x:run]).rstrip()
            if text:
                d.text((PAD + x * CW, PAD + y * CH + 2), text, font=FONT, fill=fg)
            x = run
    d.text((PAD, H - PAD - 2), CAPTION, font=FONT, fill=(105, 105, 105))
    img.save(path)


def render_title(path):
    img = Image.new("RGB", (W, H), DEFAULT_BG)
    d = ImageDraw.Draw(img)
    d.text((PAD, H // 2 - 110), "HelioQNX", font=FONT_BIG, fill=(120, 225, 120))
    d.text((PAD, H // 2 - 30), "Real-time photovoltaic string monitoring on QNX 8.0",
           font=FONT_MID, fill=(225, 225, 225))
    d.text((PAD, H // 2 + 20), "resource manager / devctl / pulse alerts / live dashboard",
           font=FONT_MID, fill=(160, 160, 160))
    d.text((PAD, H // 2 + 90), "QNX SDP 8.0 - QEMU x86_64 - serial console recording",
           font=FONT_MID, fill=(160, 160, 160))
    d.text((PAD, H - PAD - 2), CAPTION, font=FONT, fill=(105, 105, 105))
    img.save(path)


def main():
    if os.path.isdir(OUTDIR):
        shutil.rmtree(OUTDIR)
    os.makedirs(OUTDIR)
    chunks = []
    with open("/tmp/vid/serial.tsv") as f:
        for line in f:
            ms, hx = line.rstrip("\n").split("\t")
            chunks.append((int(ms), bytes.fromhex(hx)))
    total_ms = chunks[-1][0]
    dec = codecs.getincrementaldecoder("utf-8")("replace")
    text = dec.decode(b"".join(c for _, c in chunks))
    print("stream: %d bytes, %d chunks, last ms=%d" % (sum(len(c) for _, c in chunks), len(chunks), total_ms))
    for pat in ("ALERT", "injecting", "Startup complete", "helio_probe"):
        hits = [l for l in re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", text).splitlines() if pat in l]
        print("  %-18s %3d lines, sample: %s" % (pat, len(hits), hits[0][:90] if hits else "-"))

    # Jump-cut the slow emulated boot: keep the last 8 s of it, then play the
    # demo run itself in real time from the moment our programs start.
    clean = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", text)
    start_ms = 0
    if "helio_core 1.0.0" in clean:
        off = clean.index("helio_core 1.0.0")
        dec2 = codecs.getincrementaldecoder("utf-8")("replace")
        pos = 0
        for ms, ch in chunks:
            pos += len(dec2.decode(ch))
            if pos >= off:
                start_ms = max(0, ms - 8000)
                break
    print("start_ms=%d (boot tail kept from here)" % start_ms)

    frame = 0
    for _ in range(int(2.5 * FPS)):
        render_title(os.path.join(OUTDIR, "f%05d.png" % frame))
        frame += 1
    term = Term()
    idx = 0
    n = int(total_ms / 1000.0 * FPS)
    for i in range(n + 1):
        target = i * (1000.0 / FPS)
        while idx < len(chunks) and chunks[idx][0] <= target:
            term.feed(dec.decode(chunks[idx][1]))
            idx += 1
        if target >= start_ms:
            render_screen(term, os.path.join(OUTDIR, "f%05d.png" % frame))
            frame += 1
    print("frames:", frame, "-> %.1fs" % (frame / FPS))
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-framerate", str(FPS),
                    "-i", os.path.join(OUTDIR, "f%05d.png"), "-c:v", "libx264",
                    "-preset", "veryfast", "-crf", "26", "-pix_fmt", "yuv420p",
                    "-movflags", "+faststart", MP4], check=True)
    print("wrote", MP4, os.path.getsize(MP4) // 1024, "KB")


if __name__ == "__main__":
    main()
