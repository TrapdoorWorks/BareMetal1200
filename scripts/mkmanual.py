#!/usr/bin/env python3
"""mkmanual.py - build the user guide (manual/*.md) into one PDF.

  python3 scripts/mkmanual.py [version] [--out FILE]

Chapters are manual/NN-name.md (sorted by name; manual/metadata.yaml has the title page data, manual/manual.css the layout).
Needs pandoc and WeasyPrint (pip install weasyprint) on the PATH / in Python. Output default: release/emu68-h6-fel-<version>-manual.pdf.
Exit code 2 when a tool is missing.
"""
import datetime
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAN = os.path.join(ROOT, "manual")


def build(ver, out):
    pandoc = shutil.which("pandoc")
    if not pandoc:
        print("mkmanual: pandoc not found", file=sys.stderr)
        return 2
    try:
        import weasyprint
    except Exception as e:                                   # (a missing library of WeasyPrint raises OSError, not ImportError)
        print("mkmanual: WeasyPrint is not usable: %s" % e, file=sys.stderr)
        return 2
    chapters = sorted(glob.glob(os.path.join(MAN, "[0-9][0-9]-*.md")))
    if not chapters:
        print("mkmanual: no chapters in manual/", file=sys.stderr)
        return 1
    work = os.path.join(ROOT, "build", "manual")
    os.makedirs(work, exist_ok=True)
    html = os.path.join(work, "manual.html")
    cmd = [pandoc, "--from", "gfm+smart", "--to", "html5", "--standalone", "--toc", "--toc-depth=2", "--number-sections",
           "--metadata-file", os.path.join(MAN, "metadata.yaml"),
           "--metadata", "version=" + ver, "--metadata", "date=" + datetime.date.today().isoformat(),
           "--css", os.path.join(MAN, "manual.css"), "--embed-resources", "--resource-path", MAN,
           "-o", html] + chapters
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr)
        return 1
    out_dir = os.path.dirname(out)
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    weasyprint.HTML(filename=html).write_pdf(out)
    print("manual %s (%d chapters, %d bytes)" % (os.path.relpath(out, ROOT), len(chapters), os.path.getsize(out)))
    return 0


def main():
    args = [a for a in sys.argv[1:]]
    out = None
    if "--out" in args:
        i = args.index("--out")
        out = args[i + 1]
        del args[i:i + 2]
    ver = args[0] if args else "dev"
    if out is None:
        out = os.path.join(ROOT, "release", "emu68-h6-fel-%s-manual.pdf" % ver)
    sys.exit(build(ver, out))


main()
