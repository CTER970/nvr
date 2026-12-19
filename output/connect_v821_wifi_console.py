#!/usr/bin/env python3
"""通过 V821 串口连接 WPA2-Personal 热点，并保存脱敏诊断输出。"""

import argparse
import getpass
import shlex
import time
from pathlib import Path

import serial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ssid", default="cctteerr")
    parser.add_argument("--port", default="COM4")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument(
        "--log",
        default=str(Path(__file__).with_name("v821_wifi_serial_last.log")),
    )
    args = parser.parse_args()

    password = getpass.getpass(f"请输入热点 {args.ssid!r} 的密码（输入不显示）：")
    if not password:
        print("密码为空，未执行。")
        return 2

    transcript = bytearray()
    port = None

    def drain(seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            time.sleep(0.2)
            waiting = port.in_waiting
            if waiting:
                transcript.extend(port.read(waiting))

    def send(command):
        port.write(command.encode("utf-8") + b"\r\n")
        port.flush()

    try:
        port = serial.Serial(args.port, args.baud, timeout=0.2)
        port.reset_input_buffer()
        send("")
        drain(0.5)
        transcript.clear()

        send("wifi -o sta")
        drain(2)
        command = f"wifi -c {shlex.quote(args.ssid)} {shlex.quote(password)}"
        send(command)
        command = ""
        print("已提交连接请求，正在等待板端认证和 DHCP 结果（约 30 秒）……")
        drain(30)

        send("ifconfig wlan0; route -n")
        drain(3)
        # 串口会回显命令；任何输出显示或落盘前都必须先掩码。
        safe_text = transcript.decode("utf-8", errors="replace").replace(password, "******")
    except serial.SerialException as exc:
        print(f"串口操作失败：{exc}")
        return 2
    finally:
        password = ""
        if port is not None:
            port.close()

    text = safe_text
    log_path = Path(args.log)
    log_path.write_text(text, encoding="utf-8")
    print(text)
    print(f"脱敏日志已保存：{log_path}")
    return 0 if "inet addr:" in text else 1


if __name__ == "__main__":
    raise SystemExit(main())
