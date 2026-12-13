"""Regenerate the embedded ASCII subset of ProggyForever Regular 1.012."""
from pathlib import Path
from struct import iter_unpack, pack, pack_into, unpack_from


def u16(data, offset):
    return unpack_from(">H", data, offset)[0]


def padded(data):
    return data + bytes(-len(data) % 4)


def checksum(data):
    return sum(word for (word,) in iter_unpack(">I", padded(data))) & 0xFFFFFFFF


source = Path("build/ProggyForever-Regular.ttf").read_bytes()
tables = {}
for i in range(u16(source, 4)):
    tag, _, offset, size = unpack_from(">4sIII", source, 12 + 16 * i)
    tables[tag] = source[offset:offset + size]

# This revision maps ASCII to consecutive simple glyphs starting at glyph 3.
cmap = tables[b"cmap"]
assert unpack_from(">HHI", cmap, 4) == (0, 3, 28)
sub = cmap[28:]
segments = u16(sub, 6) // 2
assert u16(sub, 0) == 4 and u16(sub, 14) == 126
assert unpack_from(">H", sub, 16 + 2 * segments) == (32,)
assert unpack_from(">h", sub, 16 + 4 * segments) == (-29,)
assert u16(sub, 16 + 6 * segments) == 0
assert u16(tables[b"head"], 50) == 0 and u16(tables[b"hhea"], 34) == 4
glyph_ids = [0, *range(3, 98)]
glyf, loca, hmtx = (tables[tag] for tag in (b"glyf", b"loca", b"hmtx"))
outlines = bytearray()
offsets = [0]
for glyph_id in glyph_ids:
    start = 2 * u16(loca, 2 * glyph_id)
    end = 2 * u16(loca, 2 * (glyph_id + 1))
    outline = glyf[start:end]
    assert not outline or unpack_from(">h", outline)[0] >= 0
    outlines.extend(outline)
    offsets.append(len(outlines) // 2)

# Keep the original advance and side bearing of each selected glyph.
tables[b"hmtx"] = hmtx[:4] + hmtx[12:16] + hmtx[16:16 + 2 * 94]
tables[b"glyf"] = outlines
tables[b"loca"] = pack(">97H", *offsets)
tables[b"cmap"] = (
    pack(">HHHHI", 0, 1, 3, 1, 12)
    + pack(">16H", 4, 32, 0, 4, 4, 1, 0, 126, 0xFFFF, 0, 32, 0xFFFF, 0xFFE1, 1, 0, 0)
)
tables[b"post"] = pack(">I", 0x00030000) + tables[b"post"][4:32]
for tag, fmt, offset, values in [
    (b"head", ">I", 8, (0,)),
    (b"hhea", ">H", 34, (2,)),
    (b"maxp", ">H", 4, (len(glyph_ids),)),
    (b"OS/2", ">4I", 42, (1, 0, 0, 0)),
    (b"OS/2", ">2H", 64, (32, 126)),
    (b"OS/2", ">2I", 78, (1, 0)),
]:
    tables[tag] = bytearray(tables[tag])
    pack_into(fmt, tables[tag], offset, *values)
for tag in (b"FFTM", b"GDEF"):
    del tables[tag]

count = len(tables)
exponent = count.bit_length() - 1
search_range = 16 << exponent
directory = bytearray(pack(">I4H", 0x00010000, count, search_range, exponent, 16 * count - search_range))
payload = bytearray()
for tag, data in sorted(tables.items()):
    offset = 12 + 16 * count + len(payload)
    directory.extend(pack(">4sIII", tag, checksum(data), offset, len(data)))
    payload.extend(padded(data))
    if tag == b"head":
        adjustment_offset = offset + 8
font = directory + payload
pack_into(">I", font, adjustment_offset, (0xB1B0AFBA - checksum(font)) & 0xFFFFFFFF)

header = Path("src/ProggyFont.h")
notice = header.read_text(encoding="ascii").split("static const u8", 1)[0]
lines = ["    " + " ".join(f"0x{byte:02x}," for byte in font[i:i + 16]) for i in range(0, len(font), 16)]
header.write_text(notice + "static const u8 g_ProggyFont[] =\n{\n" + "\n".join(lines) + "\n};\n", encoding="ascii")
print(f"{len(font)} bytes (original: {len(source)})")
