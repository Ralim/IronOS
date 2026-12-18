from make_translation import get_cjk_glyph

def show(b: bytes) -> None:
    for r in range(16):
        line = ""
        for c in range(12):
            v = b[(r // 8) * 12 + c]
            line += "#" if (v >> (r % 8)) & 1 else "."
        print(line)

show(get_cjk_glyph("!"))