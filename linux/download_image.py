#!/usr/bin/env python3
"""Download cnlohr's mini-rv32ima header, 64 MiB DTB, and prebuilt RISC-V Linux
kernel + BusyBox initramfs image for f64OS.

Output files:
  - linux/mini-rv32ima.h
  - linux/default64mbdtc.h
  - disk_files/linux/linux.img  (uncompressed RISC-V Linux 6.1.14 Image)
"""
import io
import os
import sys
import urllib.request
import zipfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
OUT_DIR = os.path.normpath(os.path.join(SCRIPT_DIR, "..", "disk_files", "linux"))

HDR_URL = "https://raw.githubusercontent.com/cnlohr/mini-rv32ima/master/mini-rv32ima/mini-rv32ima.h"
DTB_URL = "https://raw.githubusercontent.com/cnlohr/mini-rv32ima/master/mini-rv32ima/default64mbdtc.h"
IMG_ZIP_URL = "https://raw.githubusercontent.com/cnlohr/mini-rv32ima-images/master/images/linux-6.1.14-rv32nommu-cnl-1.zip"


def download_bytes(url: str) -> bytes:
    print(f"Downloading {url} ...")
    req = urllib.request.Request(url, headers={"User-Agent": "f64OS-linux-fetcher/1.0"})
    with urllib.request.urlopen(req) as resp:
        data = resp.read()
    print(f"  {len(data)} bytes")
    return data


def main() -> int:
    os.makedirs(OUT_DIR, exist_ok=True)

    hdr_path = os.path.join(SCRIPT_DIR, "mini-rv32ima.h")
    if not os.path.exists(hdr_path):
        open(hdr_path, "wb").write(download_bytes(HDR_URL))
    else:
        print(f"Already have {hdr_path}")

    dtb_path = os.path.join(SCRIPT_DIR, "default64mbdtc.h")
    if not os.path.exists(dtb_path):
        open(dtb_path, "wb").write(download_bytes(DTB_URL))
    else:
        print(f"Already have {dtb_path}")

    img_path = os.path.join(OUT_DIR, "linux.img")
    if not os.path.exists(img_path):
        zbytes = download_bytes(IMG_ZIP_URL)
        with zipfile.ZipFile(io.BytesIO(zbytes)) as zf:
            names = [n for n in zf.namelist() if not n.endswith("/")]
            print(f"  Zip contents: {names}")
            # Pick the largest file (the kernel Image)
            target = max(names, key=lambda n: zf.getinfo(n).file_size)
            img_data = zf.read(target)
            open(img_path, "wb").write(img_data)
            print(f"  Extracted {target} -> {img_path} ({len(img_data) / (1 << 20):.2f} MiB)")
    else:
        print(f"Already have {img_path}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
