"""Writes the Lua API reference into pages/reference from a reblue build.

Runs once when mkdocs starts, for both `mkdocs build` and `mkdocs serve`. A run
on every rebuild would write into the watched pages folder and rebuild again.
REBLUE_EXE selects the exe. The default is the debug build of this checkout.
"""

import logging
import os
import subprocess
from pathlib import Path

from mkdocs.exceptions import PluginError

log = logging.getLogger("mkdocs.hooks.lua_reference")

SITE = Path(__file__).resolve().parent.parent
REFERENCE = SITE / "pages" / "reference"
DEFAULT_EXE = SITE.parent.parent / "out" / "build" / "win-amd64-debug" / "reblue.exe"
TIMEOUT_SECONDS = 120


def on_startup(command, dirty):
    exe = Path(os.environ.get("REBLUE_EXE", DEFAULT_EXE))
    generated = (REFERENCE / "libraries").is_dir()
    if not exe.is_file():
        if generated:
            log.warning("%s not found, the site uses the reference pages from the last run", exe)
            return
        raise PluginError(f"{exe} not found. Build reblue or set REBLUE_EXE to a reblue exe.")

    log.info("Writing the Lua reference with %s", exe)
    result = subprocess.run(
        [str(exe), f"--lua-docs={REFERENCE}"],
        timeout=TIMEOUT_SECONDS,
        check=False,
    )
    if result.returncode != 0:
        raise PluginError(
            f"{exe.name} --lua-docs exited with code {result.returncode}. The reblue log has the reason."
        )
