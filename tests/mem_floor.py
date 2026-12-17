"""rshell 空闲底噪的区域级剖析：走一遍地址空间，把 committed private 归类。

    python tests/mem_floor.py --exe build/testmerge/rshell-gui.exe [--seconds 8]

PrivateUsage 只给一个总数，看不出钱花在哪。这里用 VirtualQuery 逐区域累加，
按「线程栈样区域 / 大块堆段 / 其它」分桶，并列出最大的若干块。
"""
from pathlib import Path
import argparse
import ctypes
import os
import subprocess
import sys
import tempfile
import time
from ctypes import wintypes

import psutil

MEM_COMMIT = 0x1000
MEM_RESERVE = 0x2000
MEM_FREE = 0x10000
MEM_PRIVATE = 0x20000
MEM_MAPPED = 0x40000
MEM_IMAGE = 0x1000000
PAGE_READWRITE = 0x04

STACK_RESERVE = 0x100000  # 线程栈默认预留 1 MB


class MEMORY_BASIC_INFORMATION(ctypes.Structure):
    _fields_ = [
        ("BaseAddress", ctypes.c_void_p),
        ("AllocationBase", ctypes.c_void_p),
        ("AllocationProtect", wintypes.DWORD),
        ("PartitionId", wintypes.WORD),
        ("RegionSize", ctypes.c_size_t),
        ("State", wintypes.DWORD),
        ("Protect", wintypes.DWORD),
        ("Type", wintypes.DWORD),
    ]


_k32 = ctypes.WinDLL("kernel32", use_last_error=True)
_k32.OpenProcess.restype = wintypes.HANDLE
_k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
_k32.CloseHandle.restype = wintypes.BOOL
_k32.CloseHandle.argtypes = [wintypes.HANDLE]
# VirtualQuery 只查本进程；跨进程要用带句柄的 VirtualQueryEx
_virtual_query_ex = ctypes.WinDLL("kernelbase").VirtualQueryEx
_virtual_query_ex.argtypes = [wintypes.HANDLE, ctypes.c_void_p,
                              ctypes.POINTER(MEMORY_BASIC_INFORMATION), ctypes.c_size_t]
_virtual_query_ex.restype = ctypes.c_size_t


def walk(handle, limit=0x7FF000000000):
    """返回 (committed_private, reserved_private, 分桶, 最大块列表, 区域计数, 直方图)。"""
    buckets = {"stack": 0, "large": 0, "other": 0}
    largest = []
    histogram = {}
    committed_private = 0
    reserved_private = 0
    regions = 0
    address = 0
    while address < limit:
        info = MEMORY_BASIC_INFORMATION()
        if not _virtual_query_ex(handle, address, ctypes.byref(info), ctypes.sizeof(info)):
            break
        regions += 1
        size = info.RegionSize
        key = (info.Type, info.State)
        count, total = histogram.get(key, (0, 0))
        histogram[key] = (count + 1, total + size)
        if size and info.Type == MEM_PRIVATE:
            if info.State == MEM_COMMIT:
                committed_private += size
                base = info.AllocationBase or 0
                if base % STACK_RESERVE == 0 and size <= STACK_RESERVE:
                    buckets["stack"] += size
                elif size >= 1024 * 1024:
                    buckets["large"] += size
                else:
                    buckets["other"] += size
                largest.append((size, info.BaseAddress or 0))
            elif info.State == MEM_RESERVE:
                reserved_private += size
        address += size or 0x1000
    largest.sort(reverse=True)
    return committed_private, reserved_private, buckets, largest[:20], regions, histogram


def mb(value):
    return value / 1048576.0


TYPE_NAMES = {0x0: "FREE", 0x20000: "PRIVATE", 0x40000: "MAPPED", 0x1000000: "IMAGE"}
STATE_NAMES = {0x1000: "COMMIT", 0x2000: "RESERVE", 0x10000: "FREE"}


def analyze(pid, label):
    handle = _k32.OpenProcess(0x0400 | 0x0010, False, pid)
    if not handle:
        print(f"{label}: OpenProcess 失败，错误 {ctypes.get_last_error()}")
        return None
    try:
        committed, reserved, buckets, largest, regions, histogram = walk(handle)
        process = psutil.Process(pid)
        info = process.memory_info()
        print(f"== {label} ==")
        print(f"  区域总数 {regions}，线程数 {process.num_threads()}")
        print(f"  psutil private {mb(info.private):7.2f} MB   wset {mb(info.wset):7.2f} MB")
        print(f"  走地址空间 committed private {mb(committed):7.2f} MB"
              f"（与 psutil 差 {mb(info.private - committed):+.2f} MB）")
        print(f"  走地址空间 reserved private  {mb(reserved):7.2f} MB")
        print(f"  分桶：线程栈样 {mb(buckets['stack']):7.2f} MB / "
              f"≥1 MB 大块 {mb(buckets['large']):7.2f} MB / "
              f"其它 {mb(buckets['other']):7.2f} MB")
        print("  Type/State 直方图：")
        for (type_, state), (count, total) in sorted(histogram.items(),
                                                    key=lambda kv: -kv[1][1]):
            if state == MEM_FREE and type_ == 0x0:
                continue  # 整段空闲地址空间，没有信息量
            print(f"    {TYPE_NAMES.get(type_, hex(type_)):8s} {STATE_NAMES.get(state, hex(state)):8s}"
                  f"  {count:5d} 块  {mb(total):10.2f} MB")
        print("  最大的 20 块 committed private：")
        for size, base in largest:
            print(f"    {mb(size):8.2f} MB  base=0x{base:012x}")
        return committed, buckets
    finally:
        _k32.CloseHandle(handle)


def launch_idle_gui(exe, seconds):
    workspace = Path(__file__).resolve().parents[1] / "build_tmp"
    workspace.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mem-floor-", dir=workspace) as temporary:
        profile = Path(temporary) / "profile"
        (profile / ".ssh").mkdir(parents=True)
        (profile / ".rshell").mkdir()
        environment = os.environ.copy()
        environment["USERPROFILE"] = str(profile)
        environment["RSHELL_SESSIONS"] = str(profile / "sessions.ini")
        environment["RSHELL_NO_CWD_SYNC"] = "1"
        process = subprocess.Popen([str(exe)], env=environment, cwd=workspace.parent,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(seconds)
        try:
            return analyze(process.pid, f"rshell-gui 空闲 {seconds}s"), process
        except Exception:
            process.terminate()
            raise


def self_baseline():
    """同一个解释器进程自己的底噪，作为对照。"""
    return analyze(os.getpid(), "对照：当前 Python 进程")


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True, help="rshell-gui.exe 路径")
    parser.add_argument("--seconds", type=float, default=8.0)
    args = parser.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.exists():
        raise SystemExit(f"找不到 {exe}")

    self_baseline()
    print()
    result, process = launch_idle_gui(exe, args.seconds)
    process.terminate()
    process.wait(timeout=20)


if __name__ == "__main__":
    main()