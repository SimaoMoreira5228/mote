#!/usr/bin/env python3

import argparse
import http.server
import os
import resource
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time


class RangeRequestHandler(http.server.BaseHTTPRequestHandler):
    audio = b""

    def log_message(self, format, *args):
        return

    def do_GET(self):
        if self.path.split("?", 1)[0] != "/tone.webm":
            self.send_error(404)
            return
        range_header = self.headers.get("Range")
        data = self.audio
        if range_header and range_header.startswith("bytes="):
            value = range_header[6:]
            if "-" not in value:
                self.send_error(416)
                return
            first, last = value.split("-", 1)
            try:
                start = int(first)
                end = int(last) if last else len(data) - 1
            except ValueError:
                self.send_error(416)
                return
            if start < 0 or start >= len(data) or end < start:
                self.send_error(416)
                return
            end = min(end, len(data) - 1)
            body = data[start : end + 1]
            self.send_response(206)
            self.send_header("Content-Type", "audio/webm")
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Range", f"bytes {start}-{end}/{len(data)}")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self.send_response(200)
        self.send_header("Content-Type", "audio/webm")
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class QuietHttpServer(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def read_smaps(pid):
    try:
        with open(f"/proc/{pid}/smaps_rollup", "r", encoding="ascii") as handle:
            text = handle.read()
    except OSError:
        return None
    fields = {}
    wanted = {
        "Pss",
        "Pss_Anon",
        "Pss_File",
        "Pss_Shmem",
        "Rss",
        "Shared_Clean",
        "Shared_Dirty",
        "Private_Clean",
        "Private_Dirty",
        "Anonymous",
        "Swap",
    }
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0].endswith(":") and parts[0][:-1] in wanted:
            try:
                fields[parts[0][:-1]] = int(parts[1])
            except ValueError:
                continue
    return fields


def read_threads(pid):
    try:
        with open(f"/proc/{pid}/status", "r", encoding="ascii") as handle:
            for line in handle:
                if line.startswith("Threads:"):
                    return int(line.split()[1])
    except OSError:
        return 0
    return 0


def drain(stream, buffer):
    try:
        chunk = stream.read()
    except (BlockingIOError, OSError):
        return buffer
    if chunk:
        buffer += chunk
    return buffer


def consume_lines(buffer, handler):
    while "\n" in buffer:
        line, buffer = buffer.split("\n", 1)
        handler(line.strip())
    return buffer


def stats_mib(values):
    if not values:
        return "n/a"
    return (
        f"{min(values) / 1024.0:.2f}/"
        f"{statistics.median(values) / 1024.0:.2f}/"
        f"{max(values) / 1024.0:.2f}"
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", default="build/release-gcc/bin/mote")
    parser.add_argument("--audio", default="tests/fixtures/tone.webm")
    parser.add_argument("--fixtures", default="tests/fixtures")
    parser.add_argument("--renderer", default="software")
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--sample-ms", type=int, default=50)
    parser.add_argument("--soak-seconds", type=int, default=0)
    args = parser.parse_args()

    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    binary = args.binary if os.path.isabs(args.binary) else os.path.join(repo_root, args.binary)
    audio_path = args.audio if os.path.isabs(args.audio) else os.path.join(repo_root, args.audio)
    fixtures = args.fixtures if os.path.isabs(args.fixtures) else os.path.join(repo_root, args.fixtures)

    with open(audio_path, "rb") as handle:
        RangeRequestHandler.audio = handle.read()
    server = QuietHttpServer(("127.0.0.1", 0), RangeRequestHandler)
    port = server.server_address[1]
    server_thread = threading.Thread(target=server.serve_forever, daemon=True)
    server_thread.start()

    data_dir = tempfile.mkdtemp(prefix="mote-stress-")
    env = os.environ.copy()
    env.setdefault("SDL_VIDEODRIVER", "x11")
    env["SDL_RENDER_DRIVER"] = args.renderer
    command = [
        binary,
        "--data-dir",
        data_dir,
        "--renderer",
        args.renderer,
        "--window-size",
        f"{args.width}x{args.height}",
        "--audio",
        "null",
        "--no-mpris",
        "--stress-benchmark",
        fixtures,
        "--stress-remote-url",
        f"http://127.0.0.1:{port}/tone.webm",
        "--stress-remote-bytes",
        str(len(RangeRequestHandler.audio)),
        "--stress-remote-duration-ms",
        "2000",
        "--stress-soak-seconds",
        str(args.soak_seconds),
    ]

    start = time.monotonic()
    process = subprocess.Popen(
        command,
        cwd=repo_root,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    os.set_blocking(process.stdout.fileno(), False)
    os.set_blocking(process.stderr.fileno(), False)
    stdout_buffer = ""
    stderr_buffer = ""
    phase = "startup"
    summary_line = ""
    samples = []
    next_sample = 0.0

    def handle_line(line):
        nonlocal phase, summary_line
        if line.startswith("stress phase="):
            phase = line.split("=", 1)[1]
        elif line.startswith("stress summary "):
            summary_line = line

    while process.poll() is None:
        stdout_buffer = drain(process.stdout, stdout_buffer)
        stdout_buffer = consume_lines(stdout_buffer, handle_line)
        stderr_buffer = drain(process.stderr, stderr_buffer)
        now = time.monotonic()
        if now >= next_sample:
            smaps = read_smaps(process.pid)
            if smaps is not None:
                samples.append(
                    {
                        "phase": phase,
                        "elapsed": now - start,
                        "pss": smaps.get("Pss", 0),
                        "rss": smaps.get("Rss", 0),
                        "anon": smaps.get("Pss_Anon", 0),
                        "file": smaps.get("Pss_File", 0),
                        "shmem": smaps.get("Pss_Shmem", 0),
                        "private_dirty": smaps.get("Private_Dirty", 0),
                        "threads": read_threads(process.pid),
                    }
                )
            next_sample = now + args.sample_ms / 1000.0
        time.sleep(0.01)

    stdout_buffer += process.stdout.read() or ""
    stdout_buffer = consume_lines(stdout_buffer, handle_line)
    if stdout_buffer.strip():
        handle_line(stdout_buffer.strip())
    stderr_buffer += process.stderr.read() or ""
    process.wait()
    wall = time.monotonic() - start
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    server.shutdown()
    server.server_close()
    shutil.rmtree(data_dir, ignore_errors=True)

    if process.returncode != 0:
        sys.stderr.write(stderr_buffer)
        sys.stderr.write(stdout_buffer)
        sys.stderr.write(f"mote exited with status {process.returncode}\n")
        return process.returncode if process.returncode > 0 else 1
    if not summary_line:
        sys.stderr.write(stdout_buffer)
        sys.stderr.write(stderr_buffer)
        sys.stderr.write("benchmark did not print a summary line\n")
        return 1

    print(f"binary: {binary}")
    print(f"command: {' '.join(command)}")
    print(f"wall_seconds: {wall:.3f}")
    print(
        "cpu_seconds: "
        f"user={usage.ru_utime:.3f} sys={usage.ru_stime:.3f} "
        f"total={usage.ru_utime + usage.ru_stime:.3f} "
        f"percent={100.0 * (usage.ru_utime + usage.ru_stime) / max(wall, 0.001):.1f}"
    )
    phase_order = ["startup", "warmup", "local", "remote", "cooldown"]
    print("pss_mib_min_median_max | rss_mib_min_median_max | pss_anon_median | pss_file_median | threads_max")
    for name in phase_order:
        phase_samples = [sample for sample in samples if sample["phase"] == name]
        if not phase_samples:
            continue
        print(
            f"{name:8s} "
            f"pss={stats_mib([s['pss'] for s in phase_samples])} "
            f"rss={stats_mib([s['rss'] for s in phase_samples])} "
            f"anon={statistics.median([s['anon'] for s in phase_samples]) / 1024.0:.2f} "
            f"file={statistics.median([s['file'] for s in phase_samples]) / 1024.0:.2f} "
            f"shmem={statistics.median([s['shmem'] for s in phase_samples]) / 1024.0:.2f} "
            f"threads={max(s['threads'] for s in phase_samples)} "
            f"samples={len(phase_samples)}"
        )
    if args.soak_seconds > 0:
        soak_samples = [sample for sample in samples if sample["phase"] in ("local", "remote")]
        if len(soak_samples) >= 4:
            quarter = max(1, len(soak_samples) // 4)
            first = soak_samples[:quarter]
            last = soak_samples[-quarter:]
            first_pss = statistics.median(sample["pss"] for sample in first) / 1024.0
            last_pss = statistics.median(sample["pss"] for sample in last) / 1024.0
            print(
                "soak_pss_mib "
                f"min_median_max={stats_mib([sample['pss'] for sample in soak_samples])} "
                f"first_quarter_median={first_pss:.2f} "
                f"last_quarter_median={last_pss:.2f} "
                f"delta={last_pss - first_pss:+.2f}"
            )
            print(
                "soak_rss_mib "
                f"min_median_max={stats_mib([sample['rss'] for sample in soak_samples])} "
                f"pss_anon_median="
                f"{statistics.median(sample['anon'] for sample in soak_samples) / 1024.0:.2f} "
                f"pss_file_median="
                f"{statistics.median(sample['file'] for sample in soak_samples) / 1024.0:.2f} "
                f"threads_max={max(sample['threads'] for sample in soak_samples)}"
            )
    print(summary_line)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
