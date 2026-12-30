r"""Bakes the UI's fonts (Outfit and Space Grotesk from deps\fonts) into src\ui_fonts.h: an anti-aliased
8 bit bitmap of every glyph in each text style, with its metrics. The app packs them into one texture at start.

Windows' GDI rasterizes the glyphs (GetGlyphOutlineW, GGO_GRAY8_BITMAP), so no font library is needed. Sizes are pixels
at 1920x1080, the size the UI is designed at.

  python -I tools\build_fonts.py
"""
import ctypes
import ctypes.wintypes as wt
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS = os.path.join(ROOT, "deps", "fonts")
OUT = os.path.join(ROOT, "src", "ui_fonts.h")

# name, file, GDI face name, weight, pixel size. The order is the FontStyle enum in ui.cpp.
STYLES = [
    ("BODY", "Outfit-wght.ttf", "Outfit", 500, 20),
    ("SMALL", "Outfit-wght.ttf", "Outfit", 500, 16),
    ("LABEL", "Outfit-wght.ttf", "Outfit", 500, 24),
    ("LABEL_BOLD", "Outfit-wght.ttf", "Outfit", 600, 24),
    ("CAPS", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 16),
    ("BUTTON", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 24),
    ("KEY", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 15),
    ("TILE", "Outfit-wght.ttf", "Outfit", 600, 22),
    ("CHIP", "Outfit-wght.ttf", "Outfit", 600, 14),
    ("H2", "SpaceGrotesk-wght.ttf", "Space Grotesk", 600, 32),
    ("TITLE", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 42),
    ("H1", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 58),
    ("HERO", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 86),
    ("CODE", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 50),
    ("LOGO_BOLD", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 28),
    ("LOGO_LIGHT", "Outfit-wght.ttf", "Outfit", 300, 28),
    ("LOGO_BOLD_LARGE", "SpaceGrotesk-wght.ttf", "Space Grotesk", 700, 58),
    ("LOGO_LIGHT_LARGE", "Outfit-wght.ttf", "Outfit", 300, 58),
]

# Printable ASCII, then a few symbols the UI uses. ui.cpp maps their UTF-8 to these glyphs.
EXTRA = [0x00B7, 0x00D7, 0x2039, 0x203A, 0x2026, 0x2013, 0x2014, 0x2019, 0x201C, 0x201D, 0x2022, 0x00AE, 0x2122, 0x00A9,
         0x2190, 0x2191, 0x2192, 0x2193]
CODEPOINTS = list(range(32, 127)) + EXTRA

gdi = ctypes.WinDLL("gdi32")
user = ctypes.WinDLL("user32")


class LOGFONTW(ctypes.Structure):
    _fields_ = [("lfHeight", wt.LONG), ("lfWidth", wt.LONG), ("lfEscapement", wt.LONG), ("lfOrientation", wt.LONG),
                ("lfWeight", wt.LONG), ("lfItalic", wt.BYTE), ("lfUnderline", wt.BYTE), ("lfStrikeOut", wt.BYTE),
                ("lfCharSet", wt.BYTE), ("lfOutPrecision", wt.BYTE), ("lfClipPrecision", wt.BYTE),
                ("lfQuality", wt.BYTE), ("lfPitchAndFamily", wt.BYTE), ("lfFaceName", wt.WCHAR * 32)]


class TEXTMETRICW(ctypes.Structure):
    _fields_ = [("tmHeight", wt.LONG), ("tmAscent", wt.LONG), ("tmDescent", wt.LONG),
                ("tmInternalLeading", wt.LONG), ("tmExternalLeading", wt.LONG), ("tmAveCharWidth", wt.LONG),
                ("tmMaxCharWidth", wt.LONG), ("tmWeight", wt.LONG), ("tmOverhang", wt.LONG),
                ("tmDigitizedAspectX", wt.LONG), ("tmDigitizedAspectY", wt.LONG), ("tmFirstChar", wt.WCHAR),
                ("tmLastChar", wt.WCHAR), ("tmDefaultChar", wt.WCHAR), ("tmBreakChar", wt.WCHAR),
                ("tmItalic", wt.BYTE), ("tmUnderlined", wt.BYTE), ("tmStruckOut", wt.BYTE),
                ("tmPitchAndFamily", wt.BYTE), ("tmCharSet", wt.BYTE)]


class GLYPHMETRICS(ctypes.Structure):
    _fields_ = [("gmBlackBoxX", wt.UINT), ("gmBlackBoxY", wt.UINT), ("gmptGlyphOrigin", wt.POINT),
                ("gmCellIncX", ctypes.c_short), ("gmCellIncY", ctypes.c_short)]


class FIXED(ctypes.Structure):
    _fields_ = [("fract", wt.WORD), ("value", ctypes.c_short)]


class MAT2(ctypes.Structure):
    _fields_ = [("eM11", FIXED), ("eM12", FIXED), ("eM21", FIXED), ("eM22", FIXED)]


gdi.CreateFontIndirectW.restype = wt.HFONT
gdi.CreateCompatibleDC.restype = wt.HDC
gdi.CreateCompatibleDC.argtypes = [wt.HDC]
gdi.SelectObject.restype = wt.HGDIOBJ
gdi.SelectObject.argtypes = [wt.HDC, wt.HGDIOBJ]
gdi.DeleteObject.restype = wt.BOOL
gdi.DeleteObject.argtypes = [wt.HGDIOBJ]
gdi.GetTextMetricsW.restype = wt.BOOL
gdi.GetTextMetricsW.argtypes = [wt.HDC, ctypes.POINTER(TEXTMETRICW)]
gdi.GetGlyphOutlineW.restype = wt.DWORD
gdi.GetGlyphOutlineW.argtypes = [wt.HDC, wt.UINT, wt.UINT, ctypes.POINTER(GLYPHMETRICS), wt.DWORD, ctypes.c_void_p,
                                 ctypes.POINTER(MAT2)]
gdi.AddFontResourceExW.argtypes = [wt.LPCWSTR, wt.DWORD, ctypes.c_void_p]
gdi.GetTextFaceW.argtypes = [wt.HDC, ctypes.c_int, wt.LPWSTR]

FR_PRIVATE = 0x10
GGO_GRAY8_BITMAP = 6
GDI_ERROR = 0xFFFFFFFF


def bake(dc, face, weight, size):
    lf = LOGFONTW()
    lf.lfHeight = -size    # character height (em), not cell height
    lf.lfWeight = weight
    lf.lfCharSet = 1       # DEFAULT_CHARSET
    lf.lfQuality = 4       # ANTIALIASED_QUALITY
    lf.lfFaceName = face
    font = gdi.CreateFontIndirectW(ctypes.byref(lf))
    old = gdi.SelectObject(dc, font)
    name = ctypes.create_unicode_buffer(64)
    gdi.GetTextFaceW(dc, 64, name)
    if not name.value.startswith(face.split()[0]):
        sys.exit("GDI chose %r instead of %r" % (name.value, face))
    tm = TEXTMETRICW()
    gdi.GetTextMetricsW(dc, ctypes.byref(tm))
    identity = MAT2(FIXED(0, 1), FIXED(0, 0), FIXED(0, 0), FIXED(0, 1))
    glyphs = []
    for cp in CODEPOINTS:
        gm = GLYPHMETRICS()
        need = gdi.GetGlyphOutlineW(dc, cp, GGO_GRAY8_BITMAP, ctypes.byref(gm), 0, None, ctypes.byref(identity))
        pixels = b""
        w = h = 0
        if need != GDI_ERROR and need > 0:
            buf = ctypes.create_string_buffer(need)
            gdi.GetGlyphOutlineW(dc, cp, GGO_GRAY8_BITMAP, ctypes.byref(gm), need, buf, ctypes.byref(identity))
            w, h = gm.gmBlackBoxX, gm.gmBlackBoxY
            pitch = (w + 3) & ~3
            raw = buf.raw
            rows = []
            for y in range(h):
                rows.append(bytes(min(255, raw[y * pitch + x] * 255 // 64) for x in range(w)))
            pixels = b"".join(rows)
        # ox: left of the bitmap from the pen; oy: top of the bitmap above the baseline
        glyphs.append((cp, w, h, gm.gmptGlyphOrigin.x, gm.gmptGlyphOrigin.y, gm.gmCellIncX, pixels))
    gdi.SelectObject(dc, old)
    gdi.DeleteObject(font)
    return tm.tmAscent, tm.tmDescent, glyphs


def main():
    for f in sorted({s[1] for s in STYLES}):
        path = os.path.join(FONTS, f)
        if not os.path.exists(path):
            sys.exit("missing %s, run tools\\fetch_deps.cmd" % path)
        if gdi.AddFontResourceExW(path, FR_PRIVATE, None) == 0:
            sys.exit("Windows couldn't load " + path)
    dc = gdi.CreateCompatibleDC(None)
    pixels = bytearray()
    glyph_lines = []
    style_lines = []
    for name, _, face, weight, size in STYLES:
        ascent, descent, glyphs = bake(dc, face, weight, size)
        style_lines.append("\t{ %d, %d, %d, %d },  // %s: %s %d, %d px" % (size, ascent, descent, len(glyph_lines), name,
                                                                             face, weight, size))
        for cp, w, h, ox, oy, adv, data in glyphs:
            glyph_lines.append("\t{ 0x%04X, %d, %d, %d, %d, %d, %d }," % (cp, w, h, ox, oy, adv, len(pixels)))
            pixels += data
    out = ["// Made by tools/build_fonts.py from Outfit (OFL-1.1) and Space Grotesk (OFL-1.1), see deps/fonts. Don't edit.",
           "#pragma once", "",
           "struct UiFontStyleData { short size, ascent, descent; short firstGlyph; };",
           "struct UiGlyphData { unsigned short codepoint; unsigned char width, height; signed char left, top; "
           "unsigned char advance; unsigned int offset; };", "",
           "const int UI_FONT_STYLES = %d, UI_GLYPHS_PER_STYLE = %d;" % (len(STYLES), len(CODEPOINTS)),
           "const UiFontStyleData UI_FONT_STYLE_DATA[] = {"] + style_lines + ["};", "",
           "const UiGlyphData UI_GLYPH_DATA[] = {"] + glyph_lines + ["};", "",
           "const unsigned int UI_GLYPH_PIXEL_BYTES = %d;" % len(pixels),
           "const unsigned char UI_GLYPH_PIXELS[] = {"]
    for i in range(0, len(pixels), 40):
        out.append("\t" + ",".join(str(b) for b in pixels[i:i + 40]) + ",")
    out.append("};")
    open(OUT, "w", newline="\n").write("\n".join(out) + "\n")
    print("Wrote %s: %d styles, %d KB of glyphs" % (OUT, len(STYLES), len(pixels) // 1024))


if __name__ == "__main__":
    main()
