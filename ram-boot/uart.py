#!/usr/bin/env python3
# uart.py <port> <log> <seconds>: record the UART; once 6.1 has a shell, send a few read-only commands.
# Refuses to open a port that another program holds.
import os, sys, time, termios, select, subprocess
port, log, sec = sys.argv[1], sys.argv[2], float(sys.argv[3])
if port.startswith('/dev/cu.') and subprocess.run(['lsof', port], capture_output=True).stdout:
    sys.exit('port is in use, not opened')
f = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
a = termios.tcgetattr(f)
a[0] = a[1] = a[3] = 0
a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
a[4] = a[5] = termios.B115200
termios.tcsetattr(f, termios.TCSANOW, a)
cmds = [b'uname -a', b'cat /proc/uptime', b'sleep 10', b'cat /proc/uptime', b'cat /proc/interrupts', b'echo R104-SHELL-$((40+2))']
buf, end, nxt, t0 = b'', time.time() + sec, None, time.time()
with open(log, 'xb', buffering=0) as o:
    while time.time() < end:
        if select.select([f], [], [], 0.2)[0]:
            try: d = os.read(f, 4096)
            except BlockingIOError: d = b''
            o.write(d); buf = (buf + d)[-20000:]
        if nxt is None and b'OK, shell on console' in buf: nxt = time.time() + 3
        if nxt and cmds and time.time() > nxt:
            c = cmds.pop(0); os.write(f, c + b'\r'); nxt = time.time() + (12 if c.startswith(b'sleep') else 1.5)
print('recorded', os.path.getsize(log), 'bytes')
