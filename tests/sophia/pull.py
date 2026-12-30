"""The private launcher must reject invalid inheritance before the role walk."""
import fcntl
import os
from pathlib import Path
import select
import socket
import subprocess
import tempfile


def refused(listener, relay=None, source=None, stage="authentication"):
    env = {"SOPHIA_SHELL_9P_SOCKET": listener.getsockname()}
    if relay is not None:
        env["SOPHIA_LAUNCH_AUTH_FD"] = str(relay)
    if source is not None:
        env["SOPHIA_PIXEL_SOURCE_FD"] = str(source)
    result = subprocess.run(["./bemenu-sophia-pull", "--serve"], env=env,
                            pass_fds=tuple({relay, source} - {None}),
                            capture_output=True, timeout=3)
    assert result.returncode == 1 and not result.stdout, result
    assert f"status=failed stage={stage}".encode() in result.stderr, result
    assert not select.select([listener], [], [], 0)[0], "unexpected connection"


with tempfile.TemporaryDirectory() as directory, socket.socket(socket.AF_UNIX) as listener:
    listener.bind(str(Path(directory) / "launcher"))
    listener.listen(1)
    refused(listener)
    client, server = socket.socketpair()
    with client, server:
        relay = client.fileno()
        refused(listener, relay)
        refused(listener, relay, relay)
        for size, sealed in ((4194303, True), (4194304, False), (4194305, True)):
            fd = os.memfd_create("invalid-source", os.MFD_ALLOW_SEALING)
            try:
                os.ftruncate(fd, size)
                if sealed:
                    fcntl.fcntl(fd, fcntl.F_ADD_SEALS, fcntl.F_SEAL_GROW |
                                fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
                refused(listener, relay, fd, "initialize")
            finally:
                os.close(fd)
        assert not select.select([server], [], [], 0)[0], "unexpected relay data"
print("Private launcher refused missing/aliased channels and invalid source extents or seals")
