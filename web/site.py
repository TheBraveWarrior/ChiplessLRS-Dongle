"""The web flasher as a finished site.

    python web/site.py            serve it at http://localhost:8000, where flashing works as well
    python web/site.py <folder>   write it to a folder, as the GitHub workflow does
"""
import functools
import http.server
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def build(site):
    shutil.copytree(ROOT / "web", site, dirs_exist_ok=True,
                    ignore=shutil.ignore_patterns("*.py", "test", "package.json", "__pycache__"))
    shutil.copytree(ROOT / "release", site / "firmware", dirs_exist_ok=True)
    version = subprocess.run(["git", "-C", ROOT, "log", "-1", "--format=%cs (%h)", "--", "release"],
                             capture_output=True, text=True, check=True).stdout
    (site / "firmware/version.txt").write_text(version)


class Handler(http.server.SimpleHTTPRequestHandler):
    # Windows may have another type for these in its registry.
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".js": "text/javascript"}


if len(sys.argv) > 1:
    build(pathlib.Path(sys.argv[1]))
else:
    with tempfile.TemporaryDirectory() as folder:
        build(pathlib.Path(folder))
        print("http://localhost:8000 (Ctrl+C to stop)", flush=True)
        handler = functools.partial(Handler, directory=folder)
        http.server.ThreadingHTTPServer(("localhost", 8000), handler).serve_forever()
