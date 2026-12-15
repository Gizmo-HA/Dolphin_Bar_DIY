#!/usr/bin/env python3
# tools/html_to_header.py
import gzip
import sys
from pathlib import Path

def main():
    src = Path(sys.argv[1])
    dst = Path(sys.argv[2])
    raw = src.read_bytes()
    gz = gzip.compress(raw, compresslevel=9, mtime=0)

    dst.parent.mkdir(parents=True, exist_ok=True)
    hex_bytes = ", ".join(f"0x{b:02x}" for b in gz)
    header = (
        "// Auto-generated from web/index.html — DO NOT EDIT\n"
        "#ifndef WEB_UI_H\n#define WEB_UI_H\n\n"
        "#include <stdint.h>\n\n"
        f"#define INDEX_HTML_GZ_LEN {len(gz)}U\n"
        f"static const uint8_t INDEX_HTML_GZ[{len(gz)}] = {{\n    {hex_bytes}\n}};\n\n"
        "#endif\n"
    )
    dst.write_text(header, encoding="utf-8")

if __name__ == "__main__":
    main()
