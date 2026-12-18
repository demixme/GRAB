#!/usr/bin/env python3
"""Generate GRAB's app icon + wordmark from the Red Hat Display font.

GRAB's mark is a "G" monogram - a dark rounded square (the app's window colour)
with a light "G" (the app's ink colour) in Red Hat Display Bold - plus a "GRAB"
wordmark for in-app / installer branding. One source, every platform icon:

    installer/GRAB-1024.png   master (reference)
    installer/GRAB.ico        Windows (NSIS installer + app)
    installer/GRAB.icns       macOS (.app bundle)
    installer/GRAB.png        256px PNG (Linux AppImage)
    installer/grab-wordmark.png   "GRAB" wordmark, light, transparent bg

Derived assets are committed (like MUXG2K); re-run this only to change the mark:

    python installer/make-icons.py [OUTPUT_DIR] [FONT.ttf]

Needs Pillow. The font defaults to the Red Hat Display variable TTF fetched to a
temp dir if not passed; pass a path to use a local copy (set to weight Bold).
Runs anywhere Pillow runs, including GitHub-hosted runners.
"""
import sys, os, tempfile, urllib.request
from PIL import Image, ImageDraw, ImageFont

# GRAB brand (src/gui/Theme.h): dark monochrome UI.
BG     = (0x13, 0x13, 0x15, 255)   # window
BORDER = (0x3a, 0x3a, 0x3f, 255)   # switchOff - a quiet edge so the tile reads on dark backgrounds
INK    = (0xf2, 0xf2, 0xef, 255)   # primary text

FONT_URL = "https://github.com/google/fonts/raw/main/ofl/redhatdisplay/RedHatDisplay%5Bwght%5D.ttf"


def load_font(path, px):
    f = ImageFont.truetype(path, px)
    try:
        f.set_variation_by_name("Bold")   # variable TTF -> pin weight 700
    except Exception:
        pass
    return f


def get_font_path(argv):
    if len(argv) > 2:
        return argv[2]
    dest = os.path.join(tempfile.gettempdir(), "RedHatDisplay-VF.ttf")
    if not os.path.exists(dest):
        urllib.request.urlretrieve(FONT_URL, dest)
    return dest


def render_icon(font_path, size=1024):
    """The 'G' monogram at 4x supersampling, downscaled for crisp edges."""
    S = size * 4
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    radius = int(S * 0.22)
    border = max(2, int(S * 0.012))
    d.rounded_rectangle([border // 2, border // 2, S - border // 2, S - border // 2],
                        radius=radius, fill=BG, outline=BORDER, width=border)
    font = load_font(font_path, int(S * 0.64))
    # anchor 'mm' centres the glyph bbox; nudge up slightly for optical balance.
    d.text((S // 2, int(S * 0.47)), "G", font=font, fill=INK, anchor="mm")
    return img.resize((size, size), Image.LANCZOS)


def render_wordmark(font_path, px=320):
    text = "GRAB"
    font = load_font(font_path, px)
    tmp = ImageDraw.Draw(Image.new("RGBA", (1, 1)))
    l, t, r, b = tmp.textbbox((0, 0), text, font=font)
    pad = int(px * 0.18)
    img = Image.new("RGBA", (r - l + 2 * pad, b - t + 2 * pad), (0, 0, 0, 0))
    ImageDraw.Draw(img).text((pad - l, pad - t), text, font=font, fill=INK)
    return img


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__))
    os.makedirs(out, exist_ok=True)
    font_path = get_font_path(sys.argv)

    master = render_icon(font_path, 1024)
    master.save(os.path.join(out, "GRAB-1024.png"))
    master.resize((256, 256), Image.LANCZOS).save(os.path.join(out, "GRAB.png"))

    ico_sizes = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]
    master.save(os.path.join(out, "GRAB.ico"), sizes=ico_sizes)

    # ICNS wants a square power-of-two master; Pillow writes the standard set from it.
    master.save(os.path.join(out, "GRAB.icns"))

    render_wordmark(font_path).save(os.path.join(out, "grab-wordmark.png"))
    print("wrote GRAB-1024.png, GRAB.png, GRAB.ico, GRAB.icns, grab-wordmark.png to", out)


if __name__ == "__main__":
    main()
