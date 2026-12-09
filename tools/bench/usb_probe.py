#!/usr/bin/env python3
"""usb_probe.py — stdlib-only (termios) diagnostic for the Genmitsu 3018-ProVer-V2.

Read-only by default. Modes:
  probe            connect, dump `$$` settings and a few `?` status reports
  pins [seconds]   poll `?` and print the `Pn:` field so limit pins can be
                   identified by hand-toggling each switch while watching bits
  send LINE        send an arbitrary GRBL line (e.g. "$J=G91X5F600") and dump replies
  reset [seconds]  send the realtime soft-reset byte (0x18) and capture RAW output
                   (markers from `make firmware_dbg` are bare chars, no newline).
                   Localizes the Candle2 soft-reset dead-end; stock fw answers 0x18
                   with its boot banner (a useful control).
  mon [seconds] [CMD]  print timestamped RX lines; rides through a board power-cycle
                   (reopens the port if the serial node disappears); optional
                   one-shot CMD sent at start (e.g. `mon 30 j` = iotest SWJ sweep)

Port auto-detected among /dev/cu.* USB-serial names; override with --port.
"""
import os, sys, time, glob, termios, tty, select

def find_port():
    pats = ["/dev/cu.usbserial*", "/dev/cu.wchusbserial*", "/dev/cu.SLAB*",
            "/dev/cu.usbmodem*", "/dev/cu.ch340*"]
    for p in pats:
        g = sorted(glob.glob(p))
        if g:
            return g[0]
    return None

def open_port(port, baud=115200):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    cf = termios.tcgetattr(fd)
    cf[0] = 0                                              # iflag: raw
    cf[1] = 0                                              # oflag: raw
    cf[2] = termios.CS8 | termios.CREAD | termios.CLOCAL   # 8N1, enable DTR
    cf[3] = 0                                              # lflag: raw, no HUPCL games
    speed = getattr(termios, "B%d" % baud)                 # macOS: assign B* directly
    cf[4] = speed
    cf[5] = speed
    if len(cf) > 6 and isinstance(cf[6], list):
        cf[6][termios.VMIN] = 1
        cf[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, cf)
    return fd

def rd(fd, timeout=0.5):
    out = b""
    end = time.time() + timeout          # absolute deadline: the board may spam
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                out += os.read(fd, 4096)
            except BlockingIOError:
                pass
    return out

def main():
    args = sys.argv[1:]
    port = None
    if "--port" in args:
        i = args.index("--port"); port = args[i + 1]; args = args[:i] + args[i + 2:]
    port = port or find_port()
    if not port:
        print("no USB-serial device found; plug in the board or pass --port"); return 1
    fd = open_port(port)
    print(f"== using {port} @115200")
    rd(fd, 0.3)
    if not args or args[0] == "probe":
        os.write(fd, b"$$\r")
        print(rd(fd, 1.5).decode(errors="replace"))
        for _ in range(3):
            os.write(fd, b"?\r")
            print(rd(fd, 0.6).decode(errors="replace"))
    elif args[0] == "pins":
        secs = float(args[1]) if len(args) > 1 else 30
        print("toggle limit switches now; watching Pn: field for", secs, "s")
        end = time.time() + secs
        last = None
        while time.time() < end:
            os.write(fd, b"?\r")
            data = rd(fd, 0.3).decode(errors="replace")
            for tok in data.split():
                if tok.startswith("Pn:"):
                    if tok != last:
                        print(time.strftime("%H:%M:%S"), tok); last = tok
                    break
    elif args[0] == "send":
        line = " ".join(args[1:])
        os.write(fd, (line + "\r").encode())
        print(rd(fd, 2.0).decode(errors="replace"))
    elif args[0] == "reset":
        # Soft-reset (0x18 = CMD_RESET) diagnostic. Sends the realtime reset byte
        # then captures RAW bytes (not line-buffered: the `make firmware_dbg`
        # reset-trace markers are bare chars with no newline). The last mark before
        # silence localizes the hang; a stream of 'F' = hard fault. Stock fw answers
        # 0x18 with its boot banner (a useful control).
        secs = float(args[1]) if len(args) > 1 else 5.0
        os.write(fd, b"\x18")
        print("sent 0x18 (soft reset); capturing raw for", secs, "s ...", flush=True)
        end = time.time() + secs
        while time.time() < end:
            chunk = rd(fd, 0.2)
            if chunk:
                print(time.strftime("%H:%M:%S"), repr(chunk), flush=True)
    elif args[0] == "mon":
        secs = float(args[1]) if len(args) > 1 else 20
        if len(args) > 2:
            # Optional one-shot command at start (e.g. `mon 30 j` for the iotest
            # SWJ sweep — live output lets the operator hit each window).
            os.write(fd, (args[2] + "\r").encode())
            print("monitoring", secs, "s; sent", repr(args[2]), "at start", flush=True)
        else:
            print("monitoring", secs, "s (timestamped lines; rides through board power-cycles)", flush=True)
        end = time.time() + secs
        buf = ""
        while time.time() < end:
            try:
                chunk = rd(fd, 0.2).decode(errors="replace")
            except OSError:
                # The adapter/board went away (e.g. power-cycle for a boot
                # capture): wait for the serial node to come back and continue.
                print(time.strftime("%H:%M:%S"), "(link lost — waiting for board to return)", flush=True)
                try:
                    os.close(fd)
                except OSError:
                    pass
                fd = None
                while time.time() < end and fd is None:
                    try:
                        fd = open_port(port)
                    except OSError:
                        time.sleep(0.5)
                if fd is None:
                    cands = sorted(glob.glob("/dev/cu.usbserial*"))
                    print("port did not return; current candidates:", cands or "(none)", flush=True)
                    break
                print(time.strftime("%H:%M:%S"), "(link restored)", flush=True)
                buf = ""
                continue
            if not chunk:
                continue
            buf += chunk
            while "\n" in buf:
                line, buf = buf.split("\n", 1)
                line = line.strip("\r")
                if line:
                    print(time.strftime("%H:%M:%S"), repr(line), flush=True)
        if buf.strip():
            print(time.strftime("%H:%M:%S"), repr(buf.strip()), flush=True)
    os.close(fd)
    return 0

if __name__ == "__main__":
    sys.exit(main())