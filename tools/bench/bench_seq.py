#!/usr/bin/env python3
"""bench_seq.py — one-shot bench diagnostic: state, jogs X/Y/Z, home.
Run detached; prints a timeline. Usage: python3 bench_seq.py
"""
import os, time, signal, usb_probe as up

signal.alarm(60)
port = up.find_port()
print('port:', port, flush=True)
fd = up.open_port(port)

def cmd(s, t):
    os.write(fd, (s + '\r').encode())
    return up.rd(fd, t).decode(errors='replace')

def st(t=0.5):
    d = cmd('?', t)
    return [x for x in d.split() if x.startswith('<')][:1] or d.replace('\r\n', ' | ')[:100]

up.rd(fd, 0.4)
print('STATE:', st(), flush=True)
s = st()
if 'Alarm' in str(s) or 'Estop' in str(s):
    print('CLEAR:', cmd('$X', 0.8).replace('\r\n', ' | ')[:120], flush=True)
for ax in 'XYZ':
    r = cmd(f'$J=G91{ax}5F600', 0.5)
    time.sleep(1.4)
    print(f'JOG {ax}: ack={r.strip()!r} status={st()}', flush=True)
print('FINAL:', st(), flush=True)
print('HOMING...', flush=True)
print('HOME:', cmd('$H', 25.0).replace('\r\n', ' | ')[:250], flush=True)
print('POST:', st(), flush=True)
os.close(fd)
print('DONE', flush=True)