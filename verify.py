"""End-to-end smoke test: generate, diff, apply, verify a 5 MB file."""

import hashlib
import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent


def binary() -> Path:
    if sys.platform == "win32":
        return ROOT / "build-win" / "Release" / "xpatch.exe"
    return ROOT / "build" / "xpatch"


def generate_file(path: Path, size: int) -> None:
    path.write_bytes(os.urandom(size))


def modify_file(src: Path, dst: Path) -> None:
    data = bytearray(src.read_bytes())

    pos = random.randint(0, len(data))
    data[pos:pos] = os.urandom(1024)

    pos = random.randint(0, len(data) - 1000)
    del data[pos:pos + 500]

    pos = random.randint(0, len(data) - 100)
    data[pos:pos + 100] = os.urandom(100)

    dst.write_bytes(data)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def run_test() -> None:
    exe = binary()
    if not exe.exists():
        sys.exit(f"xpatch binary not found at {exe}; build the project first")

    with tempfile.TemporaryDirectory(prefix="xpatch-smoke-") as folder:
        work = Path(folder)
        old, new, patch, restored = (work / name for name in ("old.bin", "new.bin", "patch.bin", "restored.bin"))

        print("Generating test files...")
        generate_file(old, 5 * 1024 * 1024)
        modify_file(old, new)

        print("Running diff...")
        subprocess.check_call([str(exe), "diff", str(old), str(new), str(patch)])

        print("Running apply...")
        subprocess.check_call([str(exe), "apply", str(old), str(patch), str(restored)])

        if sha256(new) == sha256(restored):
            new_size = new.stat().st_size
            patch_size = patch.stat().st_size
            print("SUCCESS: files match")
            print(f"New file size: {new_size}")
            print(f"Patch size:    {patch_size}")
            print(f"Ratio:         {patch_size / new_size * 100:.2f}%")
        else:
            sys.exit("FAILURE: files do not match")


if __name__ == "__main__":
    run_test()
