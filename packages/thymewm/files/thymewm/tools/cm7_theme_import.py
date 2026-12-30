#!/usr/bin/env python3
"""Build a ThymeWM theme from a CM7 (CyanogenMod 7) ROM zip.

Pulls the GingerBread UI elements out of framework-res.apk and the blue
Cyanbread ThemeChooser package, converts them to LVGL raw assets (with
nine-patch caps where the source is a .9.png) and writes a theme package
that drives ThymeWM's system UI through the "ui" block.

Host-only: needs Pillow and numpy, like theme_import.py.

Usage:
  python3 tools/cm7_theme_import.py <cm7-rom.zip> themes/cm7-cyanbread
"""
import io
import json
import os
import struct
import sys
import tempfile
import zipfile

try:
    import numpy as np
    from PIL import Image
except ImportError as exc:  # pragma: no cover
    sys.exit(f"cm7_theme_import: {exc} (install python-pillow and python-numpy)")


# output asset name -> (source apk, resource name)
IMAGES = {
    "menu_bg":     ("framework-res.apk", "menu_background.9.png"),
    "panel_bg":    ("framework-res.apk", "panel_background.9.png"),
    "btn_normal":  ("framework-res.apk", "btn_default_normal.9.png"),
    "btn_primary": ("Cyanbread.apk", "frameworks_res_btn_default_pressed.9.png"),
    "toast_bg":    ("framework-res.apk", "toast_frame.9.png"),
    "search_bg":   ("framework-res.apk", "editbox_dropdown_background_dark.9.png"),
}

ICONS = {
    "about":    ("framework-res.apk", "ic_menu_info_details.png"),
    "themes":   ("framework-res.apk", "ic_menu_manage.png"),
    "settings": ("framework-res.apk", "ic_menu_preferences.png"),
}

NAV_ICONS = {
    "nav_back":   "ic_menu_back.png",
    "nav_home":   "ic_menu_home.png",
    "nav_recent": "ic_menu_recent_history.png",
}


def find_resource(apk, name):
    """Return the best drawable entry for a resource name (mdpi first)."""
    cands = []
    for entry in apk.namelist():
        base = entry.rsplit("/", 1)[-1]
        if base != name:
            continue
        cands.append(entry)
    if not cands:
        return None
    order = ["drawable-mdpi/", "drawable-hdpi/", "drawable/", "drawable-nodpi/"]
    for pref in order:
        for c in cands:
            if pref in c:
                return c
    return cands[0]


def caps_from_nptc(raw):
    """Nine-patch caps from the compiled Android "npTc" PNG chunk."""
    if raw[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    i = 8
    data = None
    while i + 8 <= len(raw):
        ln = struct.unpack(">I", raw[i:i + 4])[0]
        typ = raw[i + 4:i + 8]
        if typ == b"npTc":
            data = raw[i + 8:i + 8 + ln]
            break
        i += 12 + ln
    if not data or len(data) < 4:
        return None
    nx, ny = data[1], data[2]
    off = 4 + 12 + 16  # header + offsets + padding
    if len(data) < off + 4 * (nx + ny):
        return None
    xs = struct.unpack(">%di" % nx, data[off:off + 4 * nx])
    off += 4 * nx
    ys = struct.unpack(">%di" % ny, data[off:off + 4 * ny])
    if nx < 2 or ny < 2:
        return None
    return xs, ys


def load_png_caps(apk, name):
    """Return (PIL image, nine-patch caps or None) for an APK resource."""
    entry = find_resource(apk, name)
    if not entry:
        return None, None
    raw = apk.read(entry)
    img = Image.open(io.BytesIO(raw)).convert("RGBA")
    caps = None
    if name.endswith(".9.png"):
        divs = caps_from_nptc(raw)
        if divs is not None:
            xs, ys = divs
            w, h = img.size
            caps = [max(0, xs[0]), max(0, ys[0]),
                    max(0, w - xs[1]), max(0, h - ys[1])]
        else:
            caps = nine_caps(img)
            if caps is not None:
                img = img.crop((1, 1, img.size[0] - 1, img.size[1] - 1))
    return img, caps


def load_png(apk, name):
    img, _ = load_png_caps(apk, name)
    return img


def nine_caps(img):
    """Stretch caps of a .9.png: [l, t, r, b] for the cropped content image."""
    w, h = img.size
    px = img.load()
    xs = [x for x in range(1, w - 1) if px[x, 0][3] > 0 and px[x, 0][0] < 32]
    ys = [y for y in range(1, h - 1) if px[0, y][3] > 0 and px[0, y][0] < 32]
    if not xs or not ys:
        return None
    x0, x1 = min(xs), max(xs)
    y0, y1 = min(ys), max(ys)
    l, t = x0 - 1, y0 - 1
    r, b = (w - 2) - (x1 - 1) - 1, (h - 2) - (y1 - 1) - 1
    return [max(0, l), max(0, t), max(0, r), max(0, b)]


def white_glyph(img):
    """Keep the alpha mask but force the glyph to white (menu icons are LA)."""
    a = np.asarray(img.convert("RGBA"), dtype=np.uint8).copy()
    a[..., 0:3] = 255
    return Image.fromarray(a, "RGBA")


def to_argb(img):
    """RGBA PIL image -> LVGL ARGB8888 raw bytes (B, G, R, A)."""
    rgba = np.asarray(img, dtype=np.uint8)
    out = np.empty_like(rgba)
    out[..., 0] = rgba[..., 2]
    out[..., 1] = rgba[..., 1]
    out[..., 2] = rgba[..., 0]
    out[..., 3] = rgba[..., 3]
    return out.tobytes()


def to_rgb565(img):
    rgb = np.asarray(img.convert("RGB"), dtype=np.uint16)
    v = ((rgb[..., 0] >> 3) << 11) | ((rgb[..., 1] >> 2) << 5) | (rgb[..., 2] >> 3)
    return v.astype("<u2").tobytes()


def hexcol(rgb):
    return "#%02x%02x%02x" % (rgb[0], rgb[1], rgb[2])


def center_rgb(img):
    w, h = img.size
    r, g, b, _ = img.getpixel((w // 2, h // 2))
    return (r, g, b)


def top_rgb(img):
    w, _ = img.size
    r, g, b, _ = img.getpixel((w // 2, 0))
    return (r, g, b)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    rom, outdir = sys.argv[1], sys.argv[2]
    os.makedirs(outdir, exist_ok=True)
    assets = os.path.join(outdir, "assets")
    icons_dir = os.path.join(assets, "icons")
    os.makedirs(icons_dir, exist_ok=True)

    apks = {}
    with tempfile.TemporaryDirectory() as td, zipfile.ZipFile(rom) as romzip:
        for apk_name, path in (
                ("framework-res.apk", "system/framework/framework-res.apk"),
                ("Cyanbread.apk", "system/app/Cyanbread.apk")):
            data = romzip.read(path)
            tmp = os.path.join(td, apk_name)
            with open(tmp, "wb") as f:
                f.write(data)
            apks[apk_name] = zipfile.ZipFile(tmp)

        images = {}
        meta = {}
        for name, (apk_name, res) in IMAGES.items():
            img, caps = load_png_caps(apks[apk_name], res)
            if img is None:
                print(f"  missing {res}, skipped")
                continue
            fn = f"assets/{name}.argb"
            with open(os.path.join(outdir, fn), "wb") as f:
                f.write(to_argb(img))
            spec = {"image": fn, "width": img.size[0], "height": img.size[1],
                    "format": "argb8888"}
            if caps:
                spec["nine"] = caps
            images[name] = spec
            meta[name] = img
            print(f"  {name}: {res} {img.size[0]}x{img.size[1]}" + (f" nine={caps}" if caps else ""))

        for name, res in NAV_ICONS.items():
            img = load_png(apks["framework-res.apk"], res)
            if img is None:
                continue
            img = white_glyph(img.resize((32, 32), Image.LANCZOS))
            fn = f"assets/{name}.argb"
            with open(os.path.join(outdir, fn), "wb") as f:
                f.write(to_argb(img))
            images[name] = {"image": fn, "width": 32, "height": 32}
            print(f"  {name}: {res}")

        icon_map = {}
        for name, (apk_name, res) in ICONS.items():
            img = load_png(apks[apk_name], res)
            if img is None:
                continue
            img = img.resize((48, 48), Image.LANCZOS)
            fn = f"assets/icons/{name}.argb"
            with open(os.path.join(outdir, fn), "wb") as f:
                f.write(to_argb(img))
            icon_map[name] = {"image": fn, "width": 48, "height": 48}
            print(f"  icon {name}: {res}")

        # Wallpaper: Cyanbread's blue gradient, centre-cropped to 320x480.
        wall = load_png(apks["Cyanbread.apk"], "wallpaper.png")
        if wall is None:
            wall = Image.new("RGB", (320, 480), (10, 26, 38))
        ww, wh = wall.size
        sc = max(320 / ww, 480 / wh)
        wall = wall.convert("RGB").resize((max(1, int(ww * sc + 0.5)), max(1, int(wh * sc + 0.5))),
                                         Image.LANCZOS)
        ox, oy = (wall.size[0] - 320) // 2, (wall.size[1] - 480) // 2
        wall = wall.crop((ox, oy, ox + 320, oy + 480))
        with open(os.path.join(outdir, "assets/wallpaper.rgb565"), "wb") as f:
            f.write(to_rgb565(wall))

        for apk in apks.values():
            apk.close()

    # Derive the palette from the imported art so the theme stays coherent.
    def opaque_center(name, fallback):
        if name not in meta:
            return fallback
        img = meta[name]
        w, h = img.size
        r, g, b, a = img.getpixel((w // 2, h // 2))
        if a < 255:  # composite over black
            r, g, b = r * a // 255, g * a // 255, b * a // 255
        return (r, g, b)

    surface = opaque_center("panel_bg", (18, 18, 18))
    outline = opaque_center("menu_bg", (70, 70, 70))
    accent = center_rgb(meta["btn_primary"]) if "btn_primary" in meta else (51, 181, 229)
    wavg = np.asarray(wall, dtype=np.float32).mean(axis=(0, 1))
    bg = tuple(int(c) for c in wavg)
    bg_end = tuple(max(0, c - 10) for c in bg)

    ui_block = {
        "surface": hexcol(surface),
        "outline": hexcol(outline),
        "text": "#e9e9e9",
        "muted": "#9aa4ac",
        "button_text": "#1c1c1c",
        "button_primary_text": "#ffffff",
        "card_radius": 6,
        "button_radius": 5,
        "panel_radius": 0,
        "card_bg": "panel_bg",
        "panel_bg": "menu_bg",
        "button_bg": "btn_normal",
        "button_primary": "btn_primary",
        "search_bg": "search_bg",
        "hud_bg": "toast_bg",
    }
    for key in ("card_bg", "panel_bg", "button_bg", "button_primary",
                "search_bg", "hud_bg"):
        if ui_block.get(key) not in images:
            ui_block.pop(key, None)

    theme = {
        "schema": 1,
        "id": "cm7-cyanbread",
        "name": "CM7 Cyanbread",
        "version": "1.0",
        "author": "CyanogenMod 7 / ThymeWM import",
        "palette": {
            "background": hexcol(bg),
            "background_end": hexcol(bg_end),
            "surface": hexcol(surface),
            "surface_alt": hexcol(tuple(min(255, c + 12) for c in surface)),
            "accent": hexcol(accent),
            "on_background": "#ffffff",
            "on_surface": "#e9e9e9",
            "on_accent": "#06202b",
            "muted": "#9aa4ac",
        },
        "wallpaper": {"type": "image", "image": "assets/wallpaper.rgb565",
                      "width": 320, "height": 480},
        "status_bar": {
            "visible": True, "height": 24, "font_size": 12,
            "show_clock": True, "clock_format": "%I:%M", "clock_align": "right",
            "show_title": False, "show_battery": True,
            "background": "#0b0b0b", "text": "#e9e9e9",
        },
        "dock": {
            "visible": True, "height": 56, "margin": 0, "floating": False,
            "radius": 0, "capacity": 5, "gap": 0, "pad_x": 0,
            "home_button": False, "tasks_button": False, "center_action": "apps",
            "icon_size": 48, "center_lift": 11, "app_slots": 4,
            "show_labels": False, "font_size": 12,
            "background": "#0b0b0b", "accent": hexcol(accent), "text": "#ffffff",
        },
        "nav_bar": {
            "visible": False, "height": 34, "background": "#0b0b0b",
            "back_image": "nav_back" if "nav_back" in images else "",
            "home_image": "nav_home" if "nav_home" in images else "",
            "recent_image": "nav_recent" if "nav_recent" in images else "",
        },
        "launcher": {
            "tile_style": "icons", "columns": 4, "padding": 0, "gap": 0,
            "tile_radius": 0, "tile_opacity": 0, "tile_shadow": False,
            "glyph_font_size": 28, "label_font_size": 12, "icon_size": 48,
            "cell_height": 76, "tile": hexcol(surface), "tile_pressed": hexcol(outline),
            "label": "#ffffff",
        },
        "editor": {"style": "carousel", "pullback": True, "orbit": True,
                   "blur_background": True, "panel_pop": True, "wrap": True,
                   "background_dim": 30},
        "motion": {"enabled": True, "duration_ms": 120},
        "images": images,
        "icons": icon_map,
        "ui": ui_block,
    }
    with open(os.path.join(outdir, "theme.json"), "w") as f:
        json.dump(theme, f, indent=2)
        f.write("\n")
    with open(os.path.join(outdir, "provenance.json"), "w") as f:
        json.dump({"source_rom": os.path.basename(rom),
                   "framework_res": "system/framework/framework-res.apk",
                   "theme_apk": "system/app/Cyanbread.apk",
                   "imported": sorted(images) + sorted(icon_map)}, f, indent=2)
        f.write("\n")
    print(f"wrote {outdir}")


if __name__ == "__main__":
    main()
