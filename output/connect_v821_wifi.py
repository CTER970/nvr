#!/usr/bin/env python3
"""安全连接 V821 到 WPA2-Personal 热点；密码仅在本机隐藏输入。"""

import argparse
import getpass
import shlex
import shutil
import subprocess
import sys
import time
from pathlib import Path

FALLBACK_ADB = Path(
    r"C:\Users\Windows\AppData\Local\Microsoft\WinGet\Packages"
    r"\Google.PlatformTools_Microsoft.Winget.Source_8wekyb3d8bbwe"
    r"\platform-tools\adb.exe"
)


def masked(text, password):
    return text.replace(password, "******") if password else text


def run(adb, serial, remote, timeout=45):
    return subprocess.run(
        [str(adb), "-s", serial, "shell", remote],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
        check=False,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ssid", default="cctteerr")
    parser.add_argument("--serial", default="20080411")
    parser.add_argument("--adb", help="adb.exe 路径；默认从 PATH 或本次 winget 安装位置查找")
    args = parser.parse_args()

    adb = args.adb or shutil.which("adb")
    if not adb and FALLBACK_ADB.is_file():
        adb = str(FALLBACK_ADB)
    if not adb:
        print("未找到 adb.exe，请新开终端后重试，或用 --adb 指定路径。", file=sys.stderr)
        return 2

    opened = run(adb, args.serial, "wifi -o sta")
    if opened.returncode != 0:
        print(masked(opened.stdout + opened.stderr, ""), file=sys.stderr)
        print("无法开启 STA 模式。", file=sys.stderr)
        return opened.returncode

    password = getpass.getpass(f"请输入 2.4 GHz 热点 {args.ssid!r} 的密码（输入不显示）：")
    if not password:
        print("密码为空；如热点确实无密码，请改用开放的测试热点并重新确认。")
        return 2

    remote = f"wifi -c {shlex.quote(args.ssid)} {shlex.quote(password)}"
    try:
        result = run(adb, args.serial, remote, timeout=60)
        output = masked(result.stdout + result.stderr, password)
        if output.strip():
            print(output, end="" if output.endswith("\n") else "\n")
        if result.returncode != 0:
            print(f"连接命令返回失败码 {result.returncode}。", file=sys.stderr)
            return result.returncode
    except subprocess.SubprocessError as exc:
        print(masked(str(exc), password), file=sys.stderr)
        return 1
    finally:
        remote = ""
        password = ""

    deadline = time.monotonic() + 30
    while True:
        status = run(adb, args.serial, "ifconfig wlan0; route -n")
        if "inet addr:" in status.stdout or time.monotonic() >= deadline:
            break
        time.sleep(2)
    print("--- wlan0 与路由 ---")
    print(status.stdout + status.stderr)
    if "inet addr:" not in status.stdout:
        print("尚未看到 IPv4 地址；请保留上方连接输出并选择“连接失败”。")
        return 1

    run(adb, args.serial, "wifi -a enable")
    print("已检测到 IPv4 地址，并已请求开启自动重连。")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except subprocess.SubprocessError as exc:
        print(
            f"连接过程异常（{type(exc).__name__}）；为避免泄露命令参数，未打印异常详情。",
            file=sys.stderr,
        )
        raise SystemExit(1)
