#!/usr/bin/env python3
"""Generate a test corpus for benchmarking the encryption backends.

The default corpus is ~13 MB across 200 files. The cipher does a per-byte
read-modify-write, so that is already ~1s of work per file - orders of
magnitude above fork/thread startup cost.
"""

import argparse
import os
import shutil


def make_files(path, count, size_kb, clean):
    if clean and os.path.isdir(path):
        shutil.rmtree(path)
    os.makedirs(path, exist_ok=True)

    chunk = size_kb * 1024
    for i in range(count):
        with open(os.path.join(path, f"test{i + 1}.txt"), "wb") as handle:
            handle.write(os.urandom(chunk))

    total_mb = (count * chunk) / (1024 * 1024)
    print(f"wrote {count} files x {size_kb} KB = {total_mb:.1f} MB into {path}/")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dir", default="test", help="output directory")
    parser.add_argument("--files", type=int, default=200, help="number of files")
    parser.add_argument("--size-kb", type=int, default=64, help="size of each file in KB")
    parser.add_argument("--clean", action="store_true", help="delete the directory first")
    args = parser.parse_args()

    make_files(args.dir, args.files, args.size_kb, args.clean)


if __name__ == "__main__":
    main()
