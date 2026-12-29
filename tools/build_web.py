"""Packs web/index.html (fonts included) into src/web_page.h. PlatformIO runs this
before every build; you can also run it by hand."""
import base64, gzip, re
from pathlib import Path
try:
    Import("env")  # noqa: F821  (only exists inside PlatformIO)
    root = Path(env["PROJECT_DIR"])  # noqa: F821
except NameError:
    root = Path(__file__).resolve().parent.parent

def page():
    html = (root / "web/index.html").read_text("utf-8")
    return re.sub(r"\{\{([\w.-]+)\}\}", lambda m: base64.b64encode((root / "web" / m[1]).read_bytes()).decode(), html)

gz = gzip.compress(page().encode(), 9, mtime=0)
text = "// Generated from web/index.html by tools/build_web.py\n#pragma once\n#include <stdint.h>\n" \
       f"static const uint8_t kPage[] = {{{','.join(map(str, gz))}}};\n"
out = root / "src/web_page.h"
if not out.exists() or out.read_text() != text:
    out.write_text(text)
print(f"Web app: {len(gz)} bytes")
