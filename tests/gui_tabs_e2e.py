"""Run the actual GUI multi-tab handlers against an isolated local SSH/SFTP server."""
from pathlib import Path
import argparse
import os
import re
import subprocess
import sys
import tempfile

import paramiko
from sftp_test_server import start_server
from sse_fake_server import full_text, reasoning_text, start_server as start_ai_server


def main():
    # 探针的 AI 调试行带中文，控制台是 GBK 时 print 会炸；一律按 UTF-8 出。
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    parser.add_argument("--cwd-hooks", action="store_true")
    parser.add_argument("--cwd-delay", type=float, default=1.8)
    args = parser.parse_args()
    if args.cwd_hooks:
        os.environ["RSHELL_TEST_CWD_DELAY"] = str(args.cwd_delay)
    executable = Path(args.exe).resolve()
    workspace = Path(__file__).resolve().parents[1]
    temporary_parent = workspace / "build_tmp"
    temporary_parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gui-tabs-e2e-", dir=temporary_parent) as temporary:
        directory = Path(temporary)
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
        outage = directory / "disconnect-network"
        host, port, stop, thread = start_server(str(remote), host_key_path=str(key_path), outage_file=outage)
        # AI 的四档场景搭这趟车：同一个进程里连着跑完，省掉四趟各弹一遍窗口。
        aiPort, aiStop = start_ai_server()
        (profile / ".ssh" / "known_hosts").write_text(
            f"[{host}]:{port} {key.get_name()} {key.get_base64()}\n", encoding="ascii"
        )
        upload = directory / "upload.bin"
        content = b"multi-tab-upload\n" * (384 * 1024)
        upload.write_bytes(content)
        reconnect_content = bytes(range(256)) * (8 * 1024)
        (remote / "reconnect-download.bin").write_bytes(reconnect_content)
        download = directory / "download.txt"
        environment = os.environ.copy()
        environment["USERPROFILE"] = str(profile)
        environment["RSHELL_SESSIONS"] = str(profile / "sessions.ini")
        environment["RSHELL_NO_CWD_SYNC"] = "1"
        environment["RSHELL_TEST_OUTAGE_FILE"] = str(outage)
        if args.cwd_hooks:
            environment.pop("RSHELL_NO_CWD_SYNC", None)
            environment["RSHELL_TEST_CWD_HOOKS"] = "1"
        environment["RSHELL_TABS_PREVIEW"] = str(temporary_parent / "session-tabs-preview.bmp")
        environment["TEMP"] = str(directory)
        environment["TMP"] = str(directory)
        environment["RSHELL_AI_TEST_PORT"] = str(aiPort)
        environment["RSHELL_AI_EXPECT"] = str(len(full_text()))
        environment["RSHELL_AI_EXPECT_REASONING"] = str(len(reasoning_text()))
        try:
            result = subprocess.run([str(executable), str(port), str(upload), str(download), str(client_key_path)],
                                    env=environment, cwd=workspace, capture_output=True,
                                    text=True, encoding="utf-8", errors="replace", timeout=100)
            print(result.stdout, end="")
            if result.returncode:
                raise RuntimeError(result.stderr or f"GUI probe exited {result.returncode}")
            assert (remote / "beta-dir" / "upload.bin").read_bytes() == content
            assert download.read_bytes() == b"alpha-download-content\n"
            assert (remote / "partial-upload.bin").read_bytes() == b"resume-upload-complete"
            assert (remote / "oversized-upload.bin").read_bytes() == b"this-is-longer-than-the-source-file"
            assert (remote / "retry-upload.bin").read_bytes() == b"prefix-data-finished"
            assert (remote / "retry-after-reconnect.bin").read_bytes() == b"prefix-data-finished"
            assert (directory / "recovered-download.bin").read_bytes() == reconnect_content
            assert (remote / "command-count.txt").read_text().splitlines() == ["issued"]
            assert not (remote / "cancelled-ai-write.txt").exists()
            assert (remote / "cancel-preserve.bin").read_bytes() == b"original-must-survive"
            assert (directory / "partial-download.bin").read_bytes() == b"resume-download-complete"
            assert (remote / "folder-copy" / "nested" / "sample.txt").read_bytes() == b"nested-content"
            assert (remote / "folder-copy" / "new.txt").read_bytes() == b"new-after-conflict"
            assert (directory / "folder-download" / "nested" / "sample.txt").read_bytes() == b"nested-content"
            assert (remote / "folder-copy" / "empty").is_dir()
            assert (directory / "folder-download" / "empty").is_dir()
            if args.cwd_hooks:
                log = (profile / ".rshell" / "gui.log").read_text(encoding="utf-8")
                times = re.findall(r"目录跟随初始化完成（(\d+) ms）", log)
                assert len(times) >= 2
                print("PASS: acknowledged OSC7 initialization latency (ms): " + ", ".join(times[:2]))
            for marker in ("STREAM steps=", "REASON steps=", "STATE limit passed",
                           "STATE approval passed"):
                assert marker in result.stdout, f"no {marker.strip()} result in output"
            print("PASS: AI streaming, reasoning, step limit and approval in one process")
            print("PASS: real concurrent SSH, Chinese input, independent SFTP, background transfers, reconnect and pending-close")
        finally:
            stop.set()
            thread.join(timeout=3)
            aiStop()


if __name__ == "__main__":
    main()
