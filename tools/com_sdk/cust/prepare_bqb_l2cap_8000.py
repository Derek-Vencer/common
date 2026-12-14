#!/usr/bin/env python3
"""Prepare an isolated, SHA-pinned BQB test library from PRO_0015."""
import hashlib
from pathlib import Path
import shutil
import tempfile

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "lib/bes/best1306p/PRO_0015"
DEST = ROOT / "out/bqb_l2cap_8000/PRO_0015"
LIB = "ibrt_libbt_common_2m_ble_gfps_anc.a"
SOURCE_SHA = "7e3a8b1994d663c44d2fb4b1b1e8217777c48225"
SOURCE_SIZE = 1026040
# Verified against this exact Git blob:
# l2cap.o, .text.l2cap_delete_channel, instruction +0x74.
OFFSET = 681136
OLD = bytes.fromhex("4f f4 fa 71")  # mov.w r1, #500
NEW = bytes.fromhex("4f f4 fa 51")  # mov.w r1, #8000
CONTEXT = bytes.fromhex("00 23 00 93 63 68 4f f4 fa 71 03 f1 1b 00 16 4a ff f7 fe ff")


def git_blob_sha(data):
    return hashlib.sha1(
        ("blob %d\0" % len(data)).encode("ascii") + data
    ).hexdigest()


def patched_archive(data):
    if len(data) != SOURCE_SIZE or git_blob_sha(data) != SOURCE_SHA:
        raise ValueError("Unexpected PRO_0015 BT Common archive; refusing to patch")
    if data[OFFSET - 6:OFFSET + 14] != CONTEXT:
        raise ValueError("Unexpected instruction context; refusing to patch")
    if data[OFFSET:OFFSET + 4] != OLD:
        raise ValueError("Unexpected timer instruction; refusing to patch")
    result = data[:OFFSET] + NEW + data[OFFSET + 4:]
    if (len(result) != len(data)
            or result[:OFFSET + 3] != data[:OFFSET + 3]
            or result[OFFSET + 4:] != data[OFFSET + 4:]
            or result[OFFSET:OFFSET + 4] != NEW):
        raise ValueError("Patch verification failed")
    return result


def main():
    original = (SOURCE / LIB).read_bytes()
    patched = patched_archive(original)
    DEST.parent.mkdir(parents=True, exist_ok=True)
    # Build a fresh copy, never modify the tracked original archive.
    with tempfile.TemporaryDirectory(prefix="prepare-", dir=DEST.parent) as tmp:
        staged = Path(tmp) / "PRO_0015"
        shutil.copytree(SOURCE, staged)
        if (staged / LIB).read_bytes() != original:
            raise ValueError("Source changed while copying")
        (staged / LIB).write_bytes(patched)
        if (staged / LIB).read_bytes() != patched:
            raise ValueError("Patched archive readback failed")
        if DEST.is_symlink():
            raise ValueError("Unexpected symlink at destination")
        if DEST.exists():
            shutil.rmtree(DEST)
        staged.rename(DEST)
    print("[NTT_BQB_L2CAP] l2cap_delete_channel +0x74: 500 -> 8000")
    print("[NTT_BQB_L2CAP] original:", SOURCE_SHA)
    print("[NTT_BQB_L2CAP] patched :", git_blob_sha(patched))
    print("[NTT_BQB_L2CAP] library :", DEST.relative_to(ROOT))


if __name__ == "__main__":
    main()
