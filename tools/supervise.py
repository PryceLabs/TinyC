"""Linux optional SIGHUP supervisor. One listener survives worker replacement."""
import argparse
import os
import select
import signal
import socket
import subprocess
import time

parser = argparse.ArgumentParser()
parser.add_argument("executable")
parser.add_argument("config")
parser.add_argument("--bind", default="127.0.0.1")
parser.add_argument("--port", type=int, default=8787)
args = parser.parse_args()
stopping = reload_pending = False


def handle(sig, frame):
    global stopping, reload_pending
    if sig == signal.SIGHUP:
        reload_pending = True
    else:
        stopping = True


def start(listener):
    read, write = os.pipe()
    try:
        child = subprocess.Popen([args.executable, "--config", args.config],
                                 pass_fds=(listener.fileno(), write),
                                 env=dict(os.environ, TINYC_LISTEN_FD=str(listener.fileno()),
                                          TINYC_READY_FD=str(write)))
    except OSError:
        os.close(read)
        return None
    finally:
        os.close(write)
    try:
        if select.select([read], [], [], 10)[0] and os.read(read, 1) == b"1":
            return child
        child.kill()
        child.wait()
        return None
    finally:
        os.close(read)


def retire(child):
    child.send_signal(signal.SIGUSR1)
    try:
        child.wait(timeout=25)
    except subprocess.TimeoutExpired:
        child.kill()
        child.wait()


for sig in (signal.SIGHUP, signal.SIGTERM, signal.SIGINT):
    signal.signal(sig, handle)
with socket.socket() as listener:
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind((args.bind, args.port))
    listener.listen(128)
    listener.setblocking(False)
    active = start(listener)
    if active is None:
        raise SystemExit("Initial worker failed")
    try:
        while not stopping:
            if active.poll() is not None:
                raise SystemExit("Worker exited unexpectedly")
            if reload_pending:
                reload_pending = False
                candidate = start(listener)
                if candidate is None:
                    print("Reload rejected. Keeping current worker.", flush=True)
                else:
                    old, active = active, candidate
                    retire(old)
                    print("Reload complete.", flush=True)
            time.sleep(.1)
    finally:
        retire(active)
