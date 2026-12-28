"""Time the title-to-file-select fade with the 1440p HD settings.

Use the ST_ROM, ST_PORT and BIOS variables from st_ctl, plus PH_TEXTURES.
The optional save is copied to a temporary directory. Measure from boot,
since a state taken on the settled file screen skips the expensive frames.
"""
import argparse
import os
from pathlib import Path
import shutil
import tempfile
import time

from st_ctl import ST


def measure(save):
    if save:
        shutil.copyfile(save, "selector.sav")
    st = ST("selector.log", extra=("--save", "selector.sav", "--single"),
            env={"PH_CONTROL_WINDOW": "1", "PH_WINSIZE": "2560x1440",
                 "PH_MENULOOK": "1", "SDL_AUDIODRIVER": "dummy"})
    try:
        for cmd in ("canvas 2560 1440", "hdscale 6", "texfilter 9", "hd2d 1",
                    "hd2dstyle 1", "textfont 1", "sun 1", "framerate 1"):
            if not st.cmd(cmd).startswith("ok"):
                raise RuntimeError(cmd)
        st.run(600)
        st.press("START")
        st.run(275)
        st.cmd("touch 128 100")
        samples = []
        for i in range(50):
            if i == 1:
                st.cmd("untouch")
            start = time.perf_counter()
            st.run(5)
            samples.append((time.perf_counter() - start) * 1000 / 5)
        where = st.cmd("where")
        if "file select" not in where:
            raise RuntimeError(f"Missed file select ({where})")
        slowest = max(sum(samples[i:i+4]) / 4 for i in range(len(samples)-3))
        print(f"Title to file select, worst 5 frames {max(samples):.2f} ms/frame, "
              f"worst 20 frames {slowest:.2f} ms/frame")
        return slowest
    finally:
        st.close()
        st.p.wait(timeout=5)
        st.log.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--save", type=Path)
    parser.add_argument("--limit", type=float, default=18.0,
                        help="Maximum mean ms/frame over 20 consecutive frames")
    args = parser.parse_args()
    save = args.save.resolve() if args.save else None
    cwd = Path.cwd()
    with tempfile.TemporaryDirectory(prefix="st-fade-") as tmp:
        try:
            os.chdir(tmp)
            elapsed = measure(save)
        finally:
            os.chdir(cwd)
    raise SystemExit(int(elapsed > args.limit))
