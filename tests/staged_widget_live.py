"""Observe a generated clock through a minute boundary in nested Hyprland."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import time


def widget_geometry(namespace):
    layers = json.loads(subprocess.check_output(["hyprctl", "layers", "-j"]))
    for monitor in layers.values():
        for level in monitor["levels"].values():
            for layer in level:
                if layer["namespace"] == namespace and layer["w"] > 0 and layer["h"] > 0:
                    return f'{layer["x"]},{layer["y"]} {layer["w"]}x{layer["h"]}'
    return None


def snapshot(geometry, path):
    subprocess.run(["grim", "-t", "ppm", "-g", geometry, str(path)], check=True, timeout=10)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("host", type=Path)
    parser.add_argument("data", type=Path)
    parser.add_argument("package")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if not runtime or runtime != os.environ.get("PLAINROOT_DEBUG_SESSION_RUNTIME_DIR"):
        parser.error("run inside a private Plainroot debug session")

    data = args.data.resolve(strict=True)
    layout = data / "plainroot-plugins/examples" / args.package / "layout.json"
    instance, = json.loads(layout.read_text(encoding="utf-8"))["widgets"]
    if instance["plugin"] != args.package:
        raise ValueError("the installed layout must select the generated package")
    namespace = "org.plainroot.Plugins." + instance["id"]
    args.output.mkdir(parents=True, exist_ok=True)
    env = {**os.environ, "XDG_DATA_DIRS": str(data), "TZ": "UTC", "LC_ALL": "C.UTF-8"}
    command = [str(args.host.resolve(strict=True)), "--config", str(layout)]
    subprocess.run([*command, "--check"], env=env, check=True, timeout=10)
    with (args.output / "host.log").open("w", encoding="utf-8") as log:
        host = subprocess.Popen([*command, "--run"], env=env, stdout=log, stderr=log)
        try:
            geometry = None
            for _ in range(100):
                if host.poll() is not None:
                    raise RuntimeError("widget host exited before presentation")
                geometry = widget_geometry(namespace)
                if geometry:
                    break
                time.sleep(0.1)
            if geometry is None:
                raise RuntimeError(f"{namespace} has no layer surface")
            time.sleep(0.5)
            before = args.output / "before.ppm"
            after = args.output / "after.ppm"
            now = time.time()
            if int(now) % 60 >= 58:
                time.sleep(62 - (now % 60))
            now = time.time()
            snapshot(geometry, before)
            boundary = int(now / 60 + 1) * 60
            time.sleep(max(0, boundary - time.time() + 0.75))
            if host.poll() is not None or widget_geometry(namespace) != geometry:
                raise RuntimeError("the widget lost its layer surface while waiting for the update")
            snapshot(geometry, after)
            if before.read_bytes() == after.read_bytes():
                raise RuntimeError("the generated clock did not change at the next minute")
            print(f"{namespace} updated from {time.strftime('%H:%M', time.gmtime(now))} "
                  f"to {time.strftime('%H:%M', time.gmtime(boundary))} UTC", flush=True)
        finally:
            if host.poll() is None:
                host.terminate()
                try:
                    host.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    host.kill()
                    host.wait()


if __name__ == "__main__":
    main()
