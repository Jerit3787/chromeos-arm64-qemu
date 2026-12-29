#!/usr/bin/env python3
"""Make Android's kernel (ARCVM, 5.10) map memory quickly in a VM inside a VM.

usage: patch.py vmlinux patched          tools/guest_update.py does this to the one in the image

For every page that do_set_pte() maps in advance, and for every page that wp_page_copy() copies, cpu_has_hw_af() reads ID_AA64MMFR1_EL1 to learn
whether the CPU marks pages as used by itself. KVM has to answer that, which takes about 0.1 ms here: opening Android's settings took 9 to 13 s
instead of 2 to 9. The two reads are replaced by the answer that Android gets here anyway, 0 (no). It's safe on every CPU: the kernel then does
the marking.
"""
import struct, sys

# function: register, the two instructions before, the three after
PLACES = {"do_set_pte": (9, (0xaa0b0153, 0x540000a0), (0x9275fa6a, 0xf2400d3f, 0x9a8a0273)),
          "wp_page_copy": (8, (0x11000508, 0xb90b8b48), (0xf2400d1f, 0x54000340, 0x2a1f03fc))}

def patch(data):
    for name, (reg, before, after) in PLACES.items():
        code = lambda insn: struct.pack("<6I", *before, insn, *after)
        old, new = code(0xd5380720 | reg), code(0xd2800000 | reg)   # mrs xN, id_aa64mmfr1_el1 -> mov xN, #0
        if data.count(new) == 1 and not data.count(old):
            continue
        if data.count(old) != 1:
            raise ValueError(f"{name}() isn't the one this was written for")
        data = data.replace(old, new)
    return data

if __name__ == "__main__":
    try: open(sys.argv[2], "wb").write(patch(open(sys.argv[1], "rb").read()))
    except ValueError as e: sys.exit(f"{sys.argv[1]}: {e}")
