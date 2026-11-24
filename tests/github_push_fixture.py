import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

keyring_code = runpy.run_path(sys.argv[1])
keyring = keyring_code["Keyring"]()
GLib = keyring_code["GLib"]
real_git = shutil.which("git")
if not real_git:
    raise SystemExit(77)

fake = r"""import base64, os, re, subprocess, sys
from pathlib import Path
args = sys.argv[1:]
git = REAL_GIT
url = "https://github.com/owner/project.git"
if "push" not in args:
    os.execv(git, [git, *args])

config_arguments = args[:args.index("push")]
assert args[-3] == "--" and args[-2] == url
assert re.fullmatch(r"[0-9a-f]{40}:refs/heads/main", args[-1])
assert "-c" in config_arguments and "http.followRedirects=false" in config_arguments
encoded = base64.b64encode(b"x-access-token:github-fixture-key").decode()
assert all("github-fixture-key" not in item and encoded not in item for item in [*args, *os.environ.values()])
rewrite = subprocess.run([git, "config", "--get-regexp", r"^url\."], capture_output=True)
assert rewrite.returncode == 1
header = subprocess.run([git, *config_arguments, "config", "--get-urlmatch", "http.extraHeader", url],
                        capture_output=True, text=True, check=True).stdout.rstrip("\n")
assert header == "Authorization: Basic " + encoded
subprocess.run([git, "cat-file", "-e", args[-1].split(":")[0] + "^{commit}"], check=True)
with Path(__file__).with_name("approved-push").open("a", encoding="utf-8") as marker:
    marker.write("called\n")
"""

with tempfile.TemporaryDirectory(prefix="plainroot-ide-push-fixture-") as directory:
    binary = Path(directory) / "git"
    binary.write_text("#!" + sys.executable + "\n" + fake.replace("REAL_GIT", repr(real_git)), encoding="utf-8")
    binary.chmod(0o700)
    env = dict(os.environ, PATH=directory + os.pathsep + os.environ["PATH"])
    loop = GLib.MainLoop()
    with subprocess.Popen([sys.argv[2], "--publish", "fixture"], env=env) as client:
        def poll():
            if client.poll() is None:
                return GLib.SOURCE_CONTINUE
            loop.quit()
            return GLib.SOURCE_REMOVE

        def deadline():
            if client.poll() is None:
                client.kill()
            loop.quit()
            return GLib.SOURCE_REMOVE

        GLib.timeout_add(40, poll)
        GLib.timeout_add_seconds(12, deadline)
        loop.run()
        status = client.wait()
    marker = binary.with_name("approved-push")
    raise SystemExit(0 if status == 0 and not keyring.failed and not keyring.items and
                     marker.is_file() and marker.read_text() == "called\n" else 1)
