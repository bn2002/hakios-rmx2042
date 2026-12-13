r"""
Patch an upstream mtkclient checkout so it can unlock the Realme 6i (MT6768) on Windows.

Two problems found on the commit pinned in setup.bat:
  1. usblib.py, win32 branch: the USE_USBDK option is commented out, so libusb never asks UsbDk
     to take the BROM device away from the kernel driver. The handshake then times out.
  2. mtk_da_handler.py connect(): on a fresh BROM connection with no .state file yet, the else
     branch never calls preloader.init(), target_config stays None and the DA step fails.

The regexes accept other indentation, so this should survive small upstream changes.
Idempotent: running it twice is fine.

  python patch_mtkclient.py [path\to\mtkclient]     (default: .\mtkclient next to this file)
"""
import os
import re
import sys

root = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    os.path.dirname(os.path.abspath(__file__)), "mtkclient")
usblib = os.path.join(root, "mtkclient", "Library", "Connection", "usblib.py")
dah = os.path.join(root, "mtkclient", "Library", "DA", "mtk_da_handler.py")


def patch_usblk(s):
    if re.search(r'^[ \t]*self\.backend\.lib\.libusb_set_option\(self\.backend\.ctx,\s*1\)[ \t]*$', s, re.M):
        return s, "already"
    pat = re.compile(
        r'^([ \t]*)# self\.backend\.lib\.libusb_set_option\(self\.backend\.ctx,\s*1\)[ \t]*\n'
        r'[ \t]*pass[ \t]*\n', re.M)
    m = pat.search(s)
    if not m:
        return s, "notfound"
    return pat.sub(lambda mm: mm.group(1) + "self.backend.lib.libusb_set_option(self.backend.ctx, 1)\n", s, count=1), "done"


def patch_connect(s):
    if "elif mtk.port.cdc.connected:" in s:
        return s, "already"
    pat = re.compile(
        r'^([ \t]*)if mtk\.port\.cdc\.connected and os\.path\.exists\(os\.path\.join\(mtk\.config\.hwparam_path, "\.state"\)\):\n'
        r'([ \t]*)mtk\.daloader\.reinit\(\)\n'
        r'[ \t]*mtk\.reinited = True\n'
        r'[ \t]*return mtk\n', re.M)
    m = pat.search(s)
    if not m:
        return s, "notfound"
    ind, body = m.group(1), m.group(2)
    add = ind + "elif mtk.port.cdc.connected:\n" + body + "mtk.preloader.init(directory=directory)\n"
    return s[:m.end()] + add + s[m.end():], "done"


def apply(path, fn, label):
    if not os.path.exists(path):
        print(f"[SKIP] {label}: file not found: {path}")
        return
    with open(path, encoding="utf-8") as f:
        s = f.read()
    s2, status = fn(s)
    if status == "already":
        print(f"[OK]   {label}: already patched, skipping")
    elif status == "notfound":
        print(f"[WARN] {label}: pattern not found (different mtkclient version?). Skipped, nothing written.")
    else:
        with open(path, "w", encoding="utf-8") as f:
            f.write(s2)
        print(f"[DONE] {label}")


apply(usblib, patch_usblk, "USE_USBDK win32")
apply(dah, patch_connect, "connect() fresh BROM")
print("\nDone. A [WARN] line means your mtkclient differs from the pinned commit; check it by hand.")