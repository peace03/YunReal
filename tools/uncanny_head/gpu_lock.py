"""Runs a command while holding the shared GPU lock (%LOCALAPPDATA%\\YunReal\\gpu_exclusive.lock).
   python gpu_lock.py [--wait minutes] -- command args...
Creates the lock only when absent (or older than 30 min) and removes only its own; the command is ended after 25 min."""
import os
import subprocess
import sys
import time

LOCK = os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "gpu_exclusive.lock")


def acquire(wait_s, tag):
    end = time.time() + wait_s
    while True:
        try:
            fd = os.open(LOCK, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            os.write(fd, tag.encode())
            os.close(fd)
            return
        except FileExistsError:
            try:
                if time.time() - os.path.getmtime(LOCK) > 30 * 60:
                    os.remove(LOCK)
                    continue
            except FileNotFoundError:
                continue
        if time.time() > end:
            sys.exit("gpu lock is held: " + open(LOCK, encoding="utf-8", errors="replace").read())
        time.sleep(0.5)


if __name__ == "__main__":
    split = sys.argv.index("--")
    head = sys.argv[1:split]
    wait = float(head[head.index("--wait") + 1]) if "--wait" in head else 0
    tag = f"uncanny_head pid={os.getpid()} {time.strftime('%F %T')}"
    acquire(wait * 60, tag)
    try:
        job = subprocess.Popen(sys.argv[split + 1:])
        try:
            code = job.wait(25 * 60)
        except subprocess.TimeoutExpired:
            # The whole tree: a surviving grandchild would keep using the GPU without the lock.
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(job.pid)], capture_output=True)
            print("gpu lock: stopped after 25 min", flush=True)
            code = 124
    finally:
        if os.path.exists(LOCK) and open(LOCK, encoding="utf-8", errors="replace").read() == tag:
            os.remove(LOCK)
    sys.exit(code)
