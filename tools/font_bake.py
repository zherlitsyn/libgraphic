#!/usr/bin/env python3
"""Prepares the built in font, and the atlas the MTSDF example uses.

    python3 tools/font_bake.py path/to/Inter-Regular.ttf

Writes two things:

  src/graphic_font_default.h
      The font as outlines, subset to printable ASCII, Cyrillic and the
      numero sign, with the digit zero remapped to the font's slashed
      variant. The library rasterises it at whatever size is asked for.

  examples/font_mtsdf_atlas.h
      A multi channel distance field of the same glyphs, produced by
      Chlumsky's msdf-atlas-gen, for examples/font_mtsdf.c. This is no
      longer part of the library: a field needs its own shader bound
      around every draw, which is too much ceremony for general text.

Needs fontTools, and msdf-atlas-gen on the path or in MSDF_ATLAS_GEN.
"""
import os
import subprocess
import sys

LIBRARY_OUT = 'src/graphic_font_default.h'
EXAMPLE_OUT = 'examples/font_mtsdf_atlas.h'

MTSDF_SIZE = 32
MTSDF_RANGE = 4.0
ASCENDER = -0.95        # negated, the way -yorigin top reports it


def codepoints():
    """Printable ASCII, Cyrillic, and the numero sign Cyrillic text wants."""
    return list(range(0x20, 0x7F)) + list(range(0x400, 0x460)) + [0x2116]


def slashed_zero(glyph_order):
    """Whichever slashed zero the font has, found by name.

    An index means nothing outside the font it came from; Inter calls
    its tabular one zero.tf.slash, other families use zero.slash.
    """
    for name in ('zero.tf.slash', 'zero.slash'):
        if name in glyph_order:
            return name
    return None


def subset_font(font_path, out_path):
    """The outlines the library embeds, with the zero swapped.

    The swap is made in the character map itself, so U+0030 simply is
    the slashed glyph: any rasteriser draws it without the library
    having to know.
    """
    from fontTools import subset
    from fontTools.ttLib import TTFont

    font = TTFont(font_path)
    zero = slashed_zero(font.getGlyphOrder())

    options = subset.Options()
    options.glyph_names = True
    options.notdef_outline = True       # a box for anything missing
    options.hinting = True              # a rasteriser may use it
    options.layout_features = []        # nothing here is shaped
    options.name_IDs = ['*']            # keep the licence and names
    options.drop_tables += ['GSUB', 'GPOS', 'GDEF', 'STAT',
                            'fvar', 'gvar', 'avar']

    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=codepoints(),
                       glyphs=[zero] if zero else [])
    subsetter.subset(font)

    if zero:
        for table in font['cmap'].tables:
            if table.isUnicode() and 0x30 in table.cmap:
                table.cmap[0x30] = zero

    font.save(out_path)

    return zero


def glyph_pairs(font_path):
    from fontTools.ttLib import TTFont

    font = TTFont(font_path)
    cmap = font.getBestCmap()
    order = font.getGlyphOrder()
    zero = slashed_zero(order)
    pairs = []

    for cp in codepoints():
        if cp not in cmap:
            continue
        name = zero if (cp == ord('0') and zero) else cmap[cp]
        pairs.append((cp, order.index(name)))

    return pairs


def read_csv(path):
    rows = {}

    for line in open(path):
        fields = line.strip().split(',')
        if len(fields) == 10:
            rows[int(float(fields[0]))] = [float(v) for v in fields[1:]]

    return rows


def mtsdf_entries(rows, pairs):
    out = []

    for cp, glyph in sorted(pairs):
        if glyph not in rows:
            continue

        adv, left, bottom, _right, _top, al, ab, ar, at = rows[glyph]
        width, height = ar - al, at - ab

        if width < 0.5 or height < 0.5:     # a space has no quad
            out.append((cp, int(adv * MTSDF_SIZE + 0.5),
                        0.0, 0.0, 0.0, 0.0, 0, 0))
            continue

        out.append((cp, int(adv * MTSDF_SIZE + 0.5),
                    round(al, 1), round(ab, 1),
                    round(width, 1), round(height, 1),
                    int(round(left * MTSDF_SIZE)),
                    int(round((bottom - ASCENDER) * MTSDF_SIZE))))

    return out


def c_array(name, data):
    lines = ['\t' + ' '.join('0x%02x,' % b for b in data[i:i + 16])
             for i in range(0, len(data), 16)]

    return ('static const unsigned char %s[%d] = {\n%s\n};\n'
            % (name, len(data), '\n'.join(lines)))


LIBRARY_HEADER = '''/* SPDX-License-Identifier: MIT */
#ifndef GRAPHIC_FONT_DEFAULT_H
#define GRAPHIC_FONT_DEFAULT_H

/*
 * The built in font, as outlines.
 *
 * Inter Regular, subset to printable ASCII, Cyrillic and the numero
 * sign, %d glyphs in %d bytes against %d for the whole family. The
 * library rasterises it at whatever size is asked for, so there is no
 * one size baked in to be wrong for somebody.
 *
 * The digit zero is remapped in the character map to %s, a zero
 * with a stroke through it, so it cannot be read as a capital O. The
 * swap lives in the font itself: whatever rasterises it draws the
 * slashed one, without the library having to know.
 *
 * Inter is under the SIL Open Font License, carried in the font's own
 * name table.
 *
 * GENERATED by tools/font_bake.py. Do not edit.
 */

%s
#endif /* GRAPHIC_FONT_DEFAULT_H */
'''

EXAMPLE_HEADER = '''/* SPDX-License-Identifier: MIT */
#ifndef FONT_MTSDF_ATLAS_H
#define FONT_MTSDF_ATLAS_H

/*
 * A multi channel distance field of the built in font, with a true
 * distance in alpha, produced by Chlumsky's msdf-atlas-gen at %d px.
 *
 * It belongs to examples/font_mtsdf.c, not to the library: drawing a
 * field takes its own shader around every draw, which is too much
 * ceremony for general text, however well it magnifies.
 *
 * GENERATED by tools/font_bake.py. Do not edit.
 */

struct font_mtsdf_glyph {
	int codepoint;
	int advance_x;
	float x, y, width, height;	/* the rectangle in the atlas */
	int offset_x, offset_y;		/* from the pen, at the base size */
};

#define FONT_MTSDF_BASE_SIZE\t%d
#define FONT_MTSDF_RANGE\t%.1ff
#define FONT_MTSDF_GLYPH_COUNT\t%d

static const struct font_mtsdf_glyph font_mtsdf_glyphs[%d] = {
%s
};

%s
#endif /* FONT_MTSDF_ATLAS_H */
'''


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 1

    font_path = sys.argv[1]
    work = '/tmp/font_bake'
    os.makedirs(work, exist_ok=True)

    # --- the library: outlines ---
    subset_path = os.path.join(work, 'subset.ttf')
    zero = subset_font(font_path, subset_path)
    subset_data = open(subset_path, 'rb').read()

    from fontTools.ttLib import TTFont
    glyph_count = len(TTFont(subset_path).getGlyphOrder())

    open(LIBRARY_OUT, 'w', newline='').write(LIBRARY_HEADER % (
        glyph_count, len(subset_data), os.path.getsize(font_path),
        zero or 'the ordinary zero',
        c_array('graphic_font_default_ttf', subset_data)))

    print('wrote %s: %d glyphs, %d bytes of outlines'
          % (LIBRARY_OUT, glyph_count, len(subset_data)))

    # --- the example: a distance field ---
    pairs = glyph_pairs(font_path)
    glyphset = os.path.join(work, 'glyphset.txt')
    open(glyphset, 'w').write(', '.join(str(g) for _, g in pairs))

    image = os.path.join(work, 'mtsdf.png')
    csv = os.path.join(work, 'mtsdf.csv')
    tool = os.environ.get('MSDF_ATLAS_GEN', 'msdf-atlas-gen')
    subprocess.run([tool, '-font', font_path, '-glyphset', glyphset,
                    '-type', 'mtsdf', '-format', 'png',
                    '-size', str(MTSDF_SIZE),
                    '-pxrange', str(int(MTSDF_RANGE)),
                    '-imageout', image, '-csv', csv, '-yorigin', 'top'],
                   check=True, stdout=subprocess.DEVNULL)

    rows = mtsdf_entries(read_csv(csv), pairs)
    table = '\n'.join('\t{ %d, %d, %.1ff, %.1ff, %.1ff, %.1ff, %d, %d },'
                      % row for row in rows)
    png = open(image, 'rb').read()

    open(EXAMPLE_OUT, 'w', newline='').write(EXAMPLE_HEADER % (
        MTSDF_SIZE, MTSDF_SIZE, MTSDF_RANGE, len(rows), len(rows),
        table, c_array('font_mtsdf_png', png)))

    print('wrote %s: %d glyphs, %d bytes of png'
          % (EXAMPLE_OUT, len(rows), len(png)))

    return 0


if __name__ == '__main__':
    sys.exit(main())
