"""Minimal ANSI terminal emulator: enough for the QNX console (clear, home,
SGR colours, CR/LF/BS/TAB, scroll)."""
COLS, ROWS = 100, 32
DEFAULT_FG = (205, 205, 205)
DEFAULT_BG = (16, 16, 18)
PALETTE = {31: (255, 90, 90), 32: (120, 225, 120), 33: (240, 220, 120),
           37: (225, 225, 225), 90: (105, 105, 105), 97: (255, 255, 255)}
BG_PALETTE = {41: (170, 30, 30), 42: (25, 110, 45), 47: (200, 200, 200)}


class Term:
    def __init__(self):
        self.buf = [[(" ", DEFAULT_FG, DEFAULT_BG) for _ in range(COLS)] for _ in range(ROWS)]
        self.x = self.y = 0
        self.fg = DEFAULT_FG
        self.bg = DEFAULT_BG
        self.state = "text"
        self.seq = ""

    def clear(self):
        self.buf = [[(" ", DEFAULT_FG, DEFAULT_BG) for _ in range(COLS)] for _ in range(ROWS)]
        self.x = self.y = 0

    def scroll(self):
        self.buf.pop(0)
        self.buf.append([(" ", DEFAULT_FG, DEFAULT_BG) for _ in range(COLS)])
        self.y = ROWS - 1

    def sgr(self, params):
        codes = [int(p) if p else 0 for p in params.split(";")] if params else [0]
        for c in codes:
            if c == 0:
                self.fg, self.bg = DEFAULT_FG, DEFAULT_BG
            elif c in PALETTE:
                self.fg = PALETTE[c]
            elif c in BG_PALETTE:
                self.bg = BG_PALETTE[c]

    def csi(self, body):
        if body.endswith(("H", "f")):
            self.x = self.y = 0
        elif body.endswith("J"):
            self.clear()
        elif body.endswith("K"):
            for xx in range(self.x, COLS):
                self.buf[self.y][xx] = (" ", self.fg, self.bg)
        elif body.endswith("m"):
            self.sgr(body[:-1])

    def feed(self, text):
        for ch in text:
            if self.state == "esc":
                self.state, self.seq = ("csi", "") if ch == "[" else ("text", "")
                continue
            if self.state == "csi":
                if "@" <= ch <= "~":
                    self.csi(self.seq + ch)
                    self.state = "text"
                else:
                    self.seq += ch
                continue
            if ch == "\x1b":
                self.state = "esc"
            elif ch == "\n":
                self.y += 1
                if self.y >= ROWS:
                    self.scroll()
            elif ch == "\r":
                self.x = 0
            elif ch == "\b":
                self.x = max(0, self.x - 1)
            elif ch == "\t":
                self.x = min(COLS - 1, (self.x // 8 + 1) * 8)
            elif ch >= " ":
                if self.x >= COLS:
                    self.x, self.y = 0, self.y + 1
                    if self.y >= ROWS:
                        self.scroll()
                self.buf[self.y][self.x] = (ch, self.fg, self.bg)
                self.x += 1
