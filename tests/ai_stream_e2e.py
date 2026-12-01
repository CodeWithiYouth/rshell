"""Drive the GUI probe against the bursty SSE server and check that text is
revealed smoothly instead of jumping once per batch.

Run: python tests/ai_stream_e2e.py --exe build/modern/rshell_gui_tabs_probe.exe
     python tests/ai_stream_e2e.py --mode reasoning --exe ...   # 超长思考过程不卡帧
"""
import argparse
import os
import socket
import subprocess
import tempfile
import threading
from pathlib import Path

from sse_fake_server import full_text, reasoning_text, start_server


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    parser.add_argument("--mode", choices=["text", "reasoning", "limit", "approval"], default="text")
    parser.add_argument("--reconnect", action="store_true")
    args = parser.parse_args()

    executable = Path(args.exe).resolve()
    workspace = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="ai-stream-", dir=workspace / "build_tmp") as tmp:
        directory = Path(tmp)
        if args.reconnect:
            # Reserve the endpoint without listening so the client's first connect is refused.
            reservation = socket.socket()
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
            stops = []

            def restore_listener():
                reservation.close()
                _, stop_server = start_server(port=port, mode=args.mode)
                stops.append(stop_server)

            timer = threading.Timer(4, restore_listener)
            timer.start()

            def stop():
                timer.cancel()
                timer.join()
                reservation.close()
                for stop_server in stops:
                    stop_server()
        else:
            port, stop = start_server(mode=args.mode)
        ini = directory / "ai.ini"
        ini.write_text(
            "provider=\n"
            f"base_url=http://127.0.0.1:{port}/v1\n"
            "model=fake-model\n"
            "redact_secrets=1\n"
            "auto_approve=0\n"
            "save_sessions=0\n"
            + ("max_steps=1\nlimit_steps=1\n" if args.mode == "limit" else ""),
            encoding="utf-8",
        )

        env = os.environ.copy()
        (directory / ".rshell").mkdir()
        env["USERPROFILE"] = str(directory)
        env["RSHELL_AI_CONFIG"] = str(ini)
        env["RSHELL_AI_PERF"] = "1"
        env["RSHELL_NO_UI_SAVE"] = "1"
        if args.mode in ("limit", "approval"):
            env["RSHELL_AI_STATE_TEST"] = args.mode
            marker = "STATE " + args.mode
        elif args.mode == "reasoning":
            env["RSHELL_AI_REASON_TEST"] = "1"
            env["RSHELL_AI_EXPECT_REASONING"] = str(len(reasoning_text()))
            marker = "REASON steps="
        else:
            env["RSHELL_AI_STREAM_TEST"] = "1"
            env["RSHELL_AI_EXPECT"] = str(len(full_text()))
            marker = "STREAM steps="
        try:
            result = subprocess.run(
                [str(executable)],
                env=env,
                cwd=workspace,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=180,
            )
        finally:
            stop()

        output = (result.stdout or "") + (result.stderr or "")
        for line in output.splitlines():
            if "STREAM" in line or "REASON" in line or "STATE" in line or "PASS" in line or "FAIL" in line or "delta" in line:
                print(line)
        if result.returncode != 0:
            print(output)
            return result.returncode
        if marker not in output:
            print(f"no {marker.strip()} result in output")
            return 1
        if args.reconnect:
            log = directory / ".rshell" / "ai-perf.log"
            if not log.is_file() or "connect-retry" not in log.read_text(encoding="utf-8"):
                print("no AI API connection retry observed")
                return 1
            print("PASS: AI API request waited for the listener to recover")
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
