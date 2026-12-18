"""Can this laptop be a worker node? (PDC project - distributed flood-relief routing)

HOW TO RUN (Windows, any Python 3, nothing to install):
  1. Close every other program you can (browser, Zoom, games, WSL, MySQL ...),
     exactly as you would on demo day.
  2. Open a terminal in the folder of this file and run:
         python node_check.py
  3. Send back the file it creates:  node_check_<COMPUTER NAME>.txt

It only READS information (CPU, RAM, disk). It changes nothing on your computer.
"""
import ctypes
import os
import platform
import shutil
import subprocess
import sys
from datetime import datetime

# ---------------------------------------------------------------------------------------------
# The SAME formula the worker program uses (src/dist/worker.cpp):
#   memory limit for table rows = min( 70% of total RAM , free RAM now - 2 GB ), at least 0.5 GB
#   (free RAM, not total: other programs already use their share; 2 GB stays free for Windows
#    and the worker itself.) The master only gives a worker regions whose rows fit in this limit.
# One travel-time row (one village, full size) = 60,333 villages x 4 bytes = 0.2413 MB.
# ---------------------------------------------------------------------------------------------
POINTS_FULL = 60333
ROW_MB = POINTS_FULL * 4 / 1e6
TABLE_GB = 13.4                       # rows held in total for the full plan (measured)
HEADROOM_GB = 2.0
PACK_MB = 60                          # worker_pack folder (programs + data)

# Villages per service region for the full plan, flood of 27 Aug 2022 (measured).
REGIONS = {9: 5063, 16: 4313, 14: 3963, 2: 3620, 11: 3491, 10: 3448, 19: 3352, 13: 3324, 20: 3210,
           1: 2553, 3: 2546, 15: 2496, 4: 2479, 21: 2086, 5: 1868, 0: 1780, 17: 1654, 18: 1440,
           7: 1230, 8: 971, 12: 637, 6: 10}


class MEMORYSTATUSEX(ctypes.Structure):
    _fields_ = [("dwLength", ctypes.c_ulong), ("dwMemoryLoad", ctypes.c_ulong),
                ("ullTotalPhys", ctypes.c_ulonglong), ("ullAvailPhys", ctypes.c_ulonglong),
                ("ullTotalPageFile", ctypes.c_ulonglong), ("ullAvailPageFile", ctypes.c_ulonglong),
                ("ullTotalVirtual", ctypes.c_ulonglong), ("ullAvailVirtual", ctypes.c_ulonglong),
                ("ullAvailExtendedVirtual", ctypes.c_ulonglong)]


def memory_gb():
    m = MEMORYSTATUSEX(); m.dwLength = ctypes.sizeof(m)
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return m.ullTotalPhys / 1e9, m.ullAvailPhys / 1e9


def powershell(cmd):
    try:
        r = subprocess.run(["powershell", "-NoProfile", "-Command", cmd], capture_output=True, text=True, timeout=30)
        return r.stdout.strip()
    except Exception:
        return ""


def main():
    if os.name != "nt":
        print("This check is for Windows laptops (the worker program is a Windows .exe).")
        return 1
    lines = []
    out = lambda s="": (print(s), lines.append(s))

    name = os.environ.get("COMPUTERNAME", platform.node())
    cpu = powershell("(Get-CimInstance Win32_Processor | Select-Object -First 1).Name") or platform.processor()
    cores = powershell("(Get-CimInstance Win32_Processor | Measure-Object NumberOfCores -Sum).Sum") or "?"
    threads = os.cpu_count()
    total, free = memory_gb()
    top = powershell("Get-Process | Group-Object Name | ForEach-Object { [pscustomobject]@{N=$_.Name; "
                     "GB=[math]::Round((($_.Group | Measure-Object PrivateMemorySize64 -Sum).Sum)/1GB,2)} } | "
                     "Sort-Object GB -Descending | Select-Object -First 8 | ForEach-Object { \"$($_.N) $($_.GB) GB\" }")
    disk = shutil.disk_usage(os.path.abspath(os.sep))
    win = platform.platform()
    bits = "64-bit" if sys.maxsize > 2 ** 32 else "32-bit Python"

    out("PDC project - worker node check")
    out(f"date: {datetime.now():%Y-%m-%d %H:%M}")
    out("=" * 60)
    out(f"computer:   {name}")
    out(f"windows:    {win} ({platform.machine()}, {bits})")
    out(f"CPU:        {cpu}")
    out(f"cores:      {cores} physical, {threads} threads")
    out(f"RAM:        {total:.1f} GB total, {free:.1f} GB free right now")
    out(f"disk C:     {disk.free / 1e9:.1f} GB free")
    out("programs using the most memory:")
    for t in (top.splitlines() if top else ["(could not read)"]):
        out(f"   {t}")
    out("-" * 60)

    limit = max(0.5, min(0.7 * total, free - HEADROOM_GB))
    out("memory limit the worker would choose (same formula as worker.cpp):")
    out(f"   min(70% of {total:.1f} GB = {0.7 * total:.1f} GB,  free {free:.1f} GB - {HEADROOM_GB:.0f} GB = {free - HEADROOM_GB:.1f} GB)")
    out(f"   = {limit:.2f} GB for travel-time rows  (one village's row = {ROW_MB:.3f} MB)")
    villages = int(limit * 1000 / ROW_MB)
    out(f"   -> room for the rows of about {villages:,} villages (the full plan needs {TABLE_GB} GB in total)")

    # Which regions could it hold? (smallest first, as the master would end up giving it)
    fit, used = [], 0.0
    for r, n in sorted(REGIONS.items(), key=lambda kv: kv[1]):
        mb = n * ROW_MB
        if used + mb <= limit * 1000:
            fit.append(r); used += mb
    big = max(REGIONS.values())
    out(f"   e.g. it could hold the {len(fit)} smallest of the 22 regions at once ({used / 1000:.2f} GB); "
        f"largest region ({big:,} villages, {big * ROW_MB / 1000:.2f} GB) fits: {'yes' if big * ROW_MB <= limit * 1000 else 'no'}")
    out("-" * 60)

    problems = []
    if bits != "64-bit":
        problems.append("Python is 32-bit (the check itself works, but say so)")
    if "64" not in platform.machine():
        problems.append("Windows is not 64-bit: the worker program cannot run")
    if disk.free / 1e6 < PACK_MB * 3:
        problems.append("very little disk space")
    if limit < 1.0:
        problems.append("less than 1 GB for rows: close programs and run this check again")
    verdict = ("CAN BE A WORKER NODE" if not problems else "CHECK THESE: " + "; ".join(problems))
    out(f"verdict:    {verdict}")
    out(f"            useful extra memory for the cluster: {limit:.2f} GB, extra CPU threads: {threads}")
    out("=" * 60)

    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), f"node_check_{name}.txt")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"\nSaved to {path}  -> please send this file back.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
