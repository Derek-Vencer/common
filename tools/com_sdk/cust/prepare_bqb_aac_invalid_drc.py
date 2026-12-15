#!/usr/bin/env python3
"""Prepare isolated PRO_0015 libraries for BQB AAC INVALID_DRC testing.

The vendor archive is intentionally not replaced. This is a pinned engineering
patch, not a BES source fix. See avdtp_parse_configures in a2dp.o.
"""
import argparse
from pathlib import Path
import shutil
import tempfile

from prepare_bqb_l2cap_8000 import (
    LIB as COMMON_LIB,
    git_blob_sha,
    patched_archive as patch_l2cap,
)

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "lib/bes/best1306p/PRO_0015"
DEST = ROOT / "out/bqb_aac_invalid_drc/PRO_0015"
PROFILE_LIB = "ibrt_libbt_profiles_sbc_enc_hfp_2m_dip_ble_gfps_anc.a"
PROFILE_SHA = "5a238ebb13a03e95889ae4f1fddbe09190bfefd7"
PATCHED_SHA = "0db15ec602a8d2af2d54b2d1a3dcd7686b7263c7"
PROFILE_SIZE = 1950230

# a2dp.o starts at archive offset 23098.
# .text.avdtp_parse_configures starts at archive offset 36674.
# Existing AAC branch: codec type 2, [r5,#4] = AAC octet 0.
# At +0x2c2..+0x2e1 check raw octet 0x81 before masking bit 0.
# 0x81 -> r3=0xe4 -> existing parse_error store at +0x1ee.
# Other values retain count_bit1(octet & 0xfe) and existing D6 check;
# the former D6 trace call is omitted to keep the function size unchanged.
# D7, D8, remaining parser, stack layout and callers are unchanged.
# SET_CONFIGURATION and RECONFIGURE both consume parse_error before apply.
# Move R_ARM_THM_CALL(count_bit1) +0x2cc -> +0x2d0.
# Replace the removed trace call relocation with R_ARM_NONE, STN_UNDEF.
PATCHES = (
    (37380,
     "2a7902f0fe0210460a92fff7feff01280a9a05d942201749fff7feffd62385e7",
     "2a79812a0ad002f0fe0210460a92fff7feff01280a9a03d9d62387e7e42385e7"),
    (279762, "cc0200000a2d0000", "d00200000a2d0000"),
    (279770, "da0200000a050300", "da02000000000000"),
)


def patch_profile(original):
    if len(original) != PROFILE_SIZE or git_blob_sha(original) != PROFILE_SHA:
        raise ValueError("Unexpected PRO_0015 BT Profiles archive; refusing to patch")
    result = bytearray(original)
    for offset, old_hex, new_hex in PATCHES:
        old, new = bytes.fromhex(old_hex), bytes.fromhex(new_hex)
        if len(old) != len(new) or result[offset:offset + len(old)] != old:
            raise ValueError("Unexpected AAC instruction/relocation context")
        result[offset:offset + len(old)] = new
    result = bytes(result)
    if len(result) != PROFILE_SIZE or git_blob_sha(result) != PATCHED_SHA:
        raise ValueError("AAC patched archive verification failed")
    if sum(a != b for a, b in zip(original, result)) != 31:
        raise ValueError("Unexpected number of changed bytes")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--l2cap", choices=("0", "1"), required=True,
                        help="Also apply the existing 8000 ms L2CAP test patch")
    args = parser.parse_args()
    originals = {PROFILE_LIB: (SOURCE / PROFILE_LIB).read_bytes()}
    outputs = {PROFILE_LIB: patch_profile(originals[PROFILE_LIB])}
    if args.l2cap == "1":
        originals[COMMON_LIB] = (SOURCE / COMMON_LIB).read_bytes()
        outputs[COMMON_LIB] = patch_l2cap(originals[COMMON_LIB])
    DEST.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="prepare-", dir=DEST.parent) as tmp:
        staged = Path(tmp) / "PRO_0015"
        shutil.copytree(SOURCE, staged)
        for name, original in originals.items():
            if (staged / name).read_bytes() != original:
                raise ValueError("Source archive changed during copy: " + name)
            (staged / name).write_bytes(outputs[name])
            if (staged / name).read_bytes() != outputs[name]:
                raise ValueError("Patched archive readback failed: " + name)
        if DEST.is_symlink():
            raise ValueError("Unexpected symlink at destination")
        if DEST.exists():
            shutil.rmtree(DEST)
        staged.rename(DEST)
    print("[NTT_BQB_AAC] AAC octet0 0x81 -> INVALID_DRC 0xE4")
    print("[NTT_BQB_AAC] original:", PROFILE_SHA)
    print("[NTT_BQB_AAC] patched :", PATCHED_SHA)
    print("[NTT_BQB_AAC] L2CAP 8000 ms:", args.l2cap)
    if args.l2cap == "1":
        print("[NTT_BQB_L2CAP] patched:", git_blob_sha(outputs[COMMON_LIB]))
    print("[NTT_BQB_AAC] library:", DEST.relative_to(ROOT))


if __name__ == "__main__":
    main()
