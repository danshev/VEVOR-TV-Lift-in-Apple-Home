#!/usr/bin/env python3
"""Regenerate the diagrams and inline them into notes/capture-plan.html.

Run:  python3 notes/src/build_html.py
"""
import base64
import re
import subprocess
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent
NOTES = SRC.parent

subprocess.run([sys.executable, str(SRC / "make_diagrams.py")], check=True)
template = (SRC / "capture-plan.template.html").read_text()


def inline(m):
    name = m.group(1)
    svg = (NOTES / "img" / f"{name}.svg").read_text().strip()
    return svg.replace("<svg ", f'<svg role="img" aria-label="{name.replace("-", " ")} diagram" ', 1)


def embed(m):
    """Embed a photo as a data URI so the page stays a single file."""
    name = m.group(1)
    data = base64.b64encode((NOTES / "img" / name).read_bytes()).decode()
    return f"data:image/jpeg;base64,{data}"


html = re.sub(r"\{\{SVG:([a-z-]+)\}\}", inline, template)
html = re.sub(r"\{\{IMG:([a-z0-9-]+\.jpg)\}\}", embed, html)
(NOTES / "capture-plan.html").write_text(html)
print("wrote", NOTES / "capture-plan.html")
