"""rshell 运行内存分布实测：探针分节归因 + 真实进程采样。

    python tests/mem_e2e.py --exe build/testmerge/rshell_mem_probe.exe \
        --gui build/testmerge/rshell_gui_tabs_probe.exe \
        --idle-gui build/testmerge/rshell-gui.exe

三段：
  A 分节归因：每节单独起一个进程（--only N），避开 CRT 堆复用前序块的干扰。
  B 真实连接：--port 指向本地 paramiko 服务器，量一条真 SSH 连接 + shell 通道。
  C 真实进程：外部轮询 rshell_gui_tabs_probe 全程的 WorkingSet / PrivateUsage，
    另量 rshell-gui 空闲启动的基线。
"""
from pathlib import Path
import argparse
import os
import subprocess
import sys
import tempfile
import time

import paramiko
import psutil
from sftp_test_server import start_server
from sse_fake_server import full_text, reasoning_text, start_server as start_ai_server

REPO = Path(__file__).resolve().parents[1]
OFFLINE_SECTIONS = 16  # mem_probe.cpp 里不需要服务器的节数
LIVE_SECTION = OFFLINE_SECTIONS + 1


def sample(process):
    """返回 (WorkingSet, PrivateUsage)。psutil 的 wset / private 已对过
    PowerShell 的 WorkingSet64 / PrivateMemorySize64，口径一致。"""
    try:
        info = process.memory_info()
    except psutil.NoSuchProcess:
        return None
    return info.wset, info.private


def mb(value):
    return value / 1048576.0


def run_probe(exe, args):
    result = subprocess.run([str(exe), *args], cwd=REPO, capture_output=True,
                            text=True, encoding="utf-8", errors="replace", timeout=300)
    if result.returncode:
        raise RuntimeError(f"mem_probe {args} 退出码 {result.returncode}\n"
                           f"stdout:\n{result.stdout}\nstderr:\n{result.stderr}")
    return result.stdout


def parse_rows(text):
    """把探针表格解析成 (标签, 峰值private, 释放后private, 峰值working)。"""
    rows = []
    for line in text.splitlines():
        if "|" not in line:
            continue
        label, *cells = [part.strip() for part in line.split("|")]
        if len(cells) != 3 or not label:
            continue
        try:
            rows.append((label, *[int(cell) for cell in cells]))
        except ValueError:
            continue
    return rows


def print_rows(rows):
    for label, peak_private, after_private, peak_working in rows:
        print(f"{label:<44} | {peak_private:>+12,} | {after_private:>+13,} | {peak_working:>+12,}")


def attribute(exe):
    print("== A 分节归因（每节独立进程，基线相同）==")
    print(f"{'项目':<44} | {'峰值private':>12} | {'释放后private':>13} | {'峰值working':>12}")
    for index in range(1, OFFLINE_SECTIONS + 1):
        rows = parse_rows(run_probe(exe, ["--only", str(index)]))
        if rows:
            print_rows(rows)
        else:
            print(f"第 {index} 节没有输出")


def live_connection(exe, port):
    print("\n== B 真实 SSH 连接 ==")
    rows = parse_rows(run_probe(exe, ["--only", str(LIVE_SECTION), "--port", str(port)]))
    if rows:
        print_rows(rows)
    else:
        print("  没有输出")


def build_fixture(directory):
    """照搬 gui_tabs_e2e.py 的远端目录与密钥，让探针能跑完整套断言。"""
    remote = directory / "remote"
    (remote / "alpha-dir").mkdir(parents=True)
    (remote / "beta-dir").mkdir()
    (remote / "alpha-dir" / "alpha.txt").write_bytes(b"alpha-download-content\n")
    (remote / "partial-upload.bin").write_bytes(b"resume-")
    (remote / "oversized-upload.bin").write_bytes(b"this-is-longer-than-the-source-file")
    (remote / "retry-upload.bin").write_bytes(b"prefix-data")
    (remote / "cancel-preserve.bin").write_bytes(b"original-must-survive")
    (remote / "resume-download.bin").write_bytes(b"resume-download-complete")
    (directory / "partial-download.bin").write_bytes(b"resume-")
    (directory / "resume-upload.bin").write_bytes(b"resume-upload-complete")
    (directory / "retry-upload.bin").write_bytes(b"prefix")
    (directory / "folder-source" / "nested").mkdir(parents=True)
    (directory / "folder-source" / "empty").mkdir()
    (directory / "folder-source" / "nested" / "sample.txt").write_bytes(b"nested-content")

    profile = directory / "profile"
    (profile / ".ssh").mkdir(parents=True)
    (profile / ".rshell").mkdir()
    key = paramiko.RSAKey.generate(2048)
    key_path = directory / "server-key"
    key.write_private_key_file(str(key_path))
    client_key_path = directory / "client-key"
    paramiko.RSAKey.generate(2048).write_private_key_file(str(client_key_path))

    upload = directory / "upload.bin"
    upload.write_bytes(b"multi-tab-upload\n" * (384 * 1024))
    return profile, key, key_path, client_key_path, upload, directory / "download.txt"


def real_process(gui_probe, directory, profile, key, key_path, client_key_path,
                 upload, download, outage, host, port):
    print("\n== C 真实进程采样（rshell_gui_tabs_probe 全程）==")
    (profile / ".ssh" / "known_hosts").write_text(
        f"[{host}]:{port} {key.get_name()} {key.get_base64()}\n", encoding="ascii")
    ai_port, ai_stop = start_ai_server()
    environment = os.environ.copy()
    environment["USERPROFILE"] = str(profile)
    environment["RSHELL_SESSIONS"] = str(profile / "sessions.ini")
    environment["RSHELL_NO_CWD_SYNC"] = "1"
    environment["RSHELL_TEST_OUTAGE_FILE"] = str(outage)
    environment["TEMP"] = str(directory)
    environment["TMP"] = str(directory)
    environment["RSHELL_AI_TEST_PORT"] = str(ai_port)
    environment["RSHELL_AI_EXPECT"] = str(len(full_text()))
    environment["RSHELL_AI_EXPECT_REASONING"] = str(len(reasoning_text()))
    try:
        process = subprocess.Popen(
            [str(gui_probe), str(port), str(upload), str(download), str(client_key_path)],
            env=environment, cwd=REPO, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace")
        samples = []
        handle = psutil.Process(process.pid)
        deadline = time.time() + 240  # gui_tabs_e2e 自己给 100 s，这里留一倍余量
        while process.poll() is None and time.time() < deadline:
            reading = sample(handle)
            if reading:
                samples.append(reading)
            time.sleep(0.05)
        stdout, stderr = process.communicate(timeout=60)
        if not samples:
            print("  没采到样本")
            return
        peak_working = max(item[0] for item in samples)
        peak_private = max(item[1] for item in samples)
        mean_working = sum(item[0] for item in samples) / len(samples)
        mean_private = sum(item[1] for item in samples) / len(samples)
        print(f"  {len(samples)} 个采样点，退出码 {process.returncode}")
        print(f"  WorkingSet   峰值 {mb(peak_working):7.2f} MB   均值 {mb(mean_working):7.2f} MB")
        print(f"  PrivateUsage 峰值 {mb(peak_private):7.2f} MB   均值 {mb(mean_private):7.2f} MB")
        if process.returncode:
            tail = (stderr or "").strip()[-400:]
            print(f"  退出码非零，stderr 尾部：\n{tail}")
    finally:
        ai_stop()


def idle_gui(gui_exe, workspace):
    print("\n== C2 rshell-gui 空闲启动基线 ==")
    with tempfile.TemporaryDirectory(prefix="mem-idle-", dir=workspace) as temporary:
        profile = Path(temporary) / "profile"
        (profile / ".ssh").mkdir(parents=True)
        (profile / ".rshell").mkdir()
        environment = os.environ.copy()
        environment["USERPROFILE"] = str(profile)
        environment["RSHELL_SESSIONS"] = str(profile / "sessions.ini")
        environment["RSHELL_NO_CWD_SYNC"] = "1"
        process = subprocess.Popen([str(gui_exe)], env=environment, cwd=REPO,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        samples = []
        handle = psutil.Process(process.pid)
        deadline = time.time() + 10  # 空闲读数到 5 s 才稳，多采几秒
        while time.time() < deadline and process.poll() is None:
            reading = sample(handle)
            if reading:
                samples.append(reading)
            time.sleep(0.05)
        process.terminate()
        process.wait(timeout=15)
        if not samples:
            print("  没采到样本（进程可能立刻退出）")
            return
        print(f"  {len(samples)} 个采样点，退出码 {process.returncode}")
        print(f"  WorkingSet   峰值 {mb(max(item[0] for item in samples)):7.2f} MB")
        print(f"  PrivateUsage 峰值 {mb(max(item[1] for item in samples)):7.2f} MB")


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True, help="rshell_mem_probe.exe 路径")
    parser.add_argument("--gui", default=None, help="rshell_gui_tabs_probe.exe 路径（可选）")
    parser.add_argument("--idle-gui", default=None, help="rshell-gui.exe 路径（可选）")
    args = parser.parse_args()

    probe = Path(args.exe).resolve()
    if not probe.exists():
        raise SystemExit(f"找不到 {probe}")

    attribute(probe)

    workspace = REPO / "build_tmp"
    workspace.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mem-e2e-", dir=workspace) as temporary:
        directory = Path(temporary)
        profile, key, key_path, client_key_path, upload, download = build_fixture(directory)
        outage = directory / "disconnect-network"
        host, port, stop, thread = start_server(str(directory / "remote"),
                                                host_key_path=str(key_path),
                                                outage_file=outage)
        try:
            live_connection(probe, port)
            if args.gui:
                real_process(Path(args.gui).resolve(), directory, profile, key, key_path,
                             client_key_path, upload, download, outage, host, port)
        finally:
            stop.set()
            thread.join(timeout=3)

    if args.idle_gui:
        idle_gui(Path(args.idle_gui).resolve(), workspace)

    print("\n完成")


if __name__ == "__main__":
    main()