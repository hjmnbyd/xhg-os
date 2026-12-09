#!/usr/bin/env python3
"""直连 QEMU 监视器 /tmp/qmon2，逐条发命令并打印输出。"""
import socket, sys, time

def main():
    cmds = sys.argv[1:]
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect("/tmp/qmon2")
    s.settimeout(0.5)
    def drain():
        out = b""
        try:
            while True:
                b = s.recv(65536)
                if not b:
                    break
                out += b
        except socket.timeout:
            pass
        return out.decode("utf-8", "replace")
    drain()  # 吃掉欢迎语
    for c in cmds:
        if c.startswith("SLEEP:"):
            time.sleep(float(c[6:])); continue
        s.sendall((c + "\n").encode())
        time.sleep(0.3)
        out = drain()
        print(f"== {c}\n{out}", end="")
    s.close()

main()
