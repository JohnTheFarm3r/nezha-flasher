"""Builds app/src/main/assets/icons.ttf from Microsoft's Fluent UI System Icons (MIT).

The Windows version uses the icons of Segoe Fluent Icons, which is part of Windows. This maps the matching open
icons to the same code points.

Usage: python make_icons.py FluentSystemIcons-Regular.ttf FluentSystemIcons-Regular.json icons.ttf   (needs fonttools)
"""
import json
import sys

from fontTools import subset
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont

ICONS = {
    0xE80F: "home", 0xE896: "arrow_download", 0xE950: "developer_board", 0xE74E: "save", 0xE8EA: "phone",
    0xE713: "settings", 0xE73E: "checkmark", 0xE711: "dismiss", 0xE72C: "arrow_clockwise", 0xE8B7: "folder",
    0xE7BA: "warning", 0xE946: "info", 0xE7E8: "power", 0xE945: "flash", 0xE8C8: "copy", 0xE76C: "chevron_right",
    0xE90F: "wrench", 0xE81E: "layer", 0xE8A5: "document", 0xE88E: "usb_plug", 0xE74D: "delete", 0xE7B8: "box",
    0xEB51: "heart",
}
SCALE = 1.2  # Fluent icons have more empty space around them than Segoe's


def main(source, names, target):
    codes = json.load(open(names, encoding="utf-8"))
    font = TTFont(source)
    cmap = font.getBestCmap()
    mapping = {}
    for code, name in ICONS.items():
        key = next(k for size in (20, 24, 16) if (k := f"ic_fluent_{name}_{size}_regular") in codes)
        mapping[code] = cmap[codes[key]]
    options = subset.Options()
    options.layout_features = []
    options.hinting = False
    options.notdef_outline = True
    subsetter = subset.Subsetter(options)
    subsetter.populate(glyphs=list(mapping.values()))
    subsetter.subset(font)

    glyphs, metrics = font.getGlyphSet(), font["hmtx"]
    scaled = {}
    for glyph in set(mapping.values()):
        table = font["glyf"][glyph]
        table.recalcBounds(font["glyf"])
        cx, cy = metrics[glyph][0] / 2, (table.yMin + table.yMax) / 2
        pen = TTGlyphPen(None)
        glyphs[glyph].draw(TransformPen(pen, (SCALE, 0, 0, SCALE, cx * (1 - SCALE), cy * (1 - SCALE))))
        scaled[glyph] = pen.glyph()
    for glyph, outline in scaled.items():
        font["glyf"][glyph] = outline
        outline.recalcBounds(font["glyf"])
        metrics[glyph] = (metrics[glyph][0], outline.xMin)
    for table in font["cmap"].tables:
        table.cmap = dict(mapping)
    font.save(target)


main(*sys.argv[1:])
