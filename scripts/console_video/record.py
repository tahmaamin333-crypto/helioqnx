"""Capture the real QNX serial console of a demo run, with timestamps.
Only reads bytes; no rendering, so the guest runs at full speed."""
import os, select, subprocess, sys, time

QEMU = "/tmp/qemu-root/usr/bin/qemu-system-x86_64"
WORKDIR = "/home/sandbox/mkq2/output"
OUT = "/tmp/vid/serial.tsv"
DUR = float(sys.argv[1]) if len(sys.argv) > 1 else 64.0

env = dict(os.environ)
env["LD_LIBRARY_PATH"] = "/tmp/qemu-root/usr/lib/x86_64-linux-gnu"
env["QEMU_MODULE_DIR"] = "/tmp/qemu-root/usr/lib/x86_64-linux-gnu/qemu"
cmd = [QEMU, "-accel", "tcg", "-cpu", "max", "-L", "/tmp/qemu-roms",
       "-drive", "file=disk-qemu,format=raw,if=ide", "-m", "1024", "-smp", "2",
       "-serial", "stdio", "-display", "none", "-no-reboot", "-nic", "none"]
p = subprocess.Popen(cmd, cwd=WORKDIR, env=env, stdin=subprocess.DEVNULL,
                     stdout=subprocess.PIPE, stderr=open("/tmp/vid/qemu.err", "wb"))
fd = p.stdout.fileno()
os.set_blocking(fd, False)
t0 = time.time()
n = 0
with open(OUT, "w") as f:
    while time.time() - t0 < DUR:
        r, _, _ = select.select([fd], [], [], 0.05)
        if not r:
            continue
        try:
            chunk = os.read(fd, 65536)
        except BlockingIOError:
            continue
        if not chunk:
            break
        f.write("%d\t%s\n" % (int((time.time() - t0) * 1000), chunk.hex()))
        n += len(chunk)
p.terminate()
try:
    p.wait(timeout=5)
except subprocess.TimeoutExpired:
    p.kill()
print("captured %d bytes over %.1fs" % (n, time.time() - t0))
