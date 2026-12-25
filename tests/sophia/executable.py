#!/usr/bin/env python3
"""Real executable over private 9P; supplied outcomes, no display/device proof."""
import errno
import os
from pathlib import Path
import select
import socket
import shutil
import subprocess
import tempfile
import time
from file_peer import Peer, exact, unpack

root = Path(__file__).resolve().parents[2]


def switches(pid):
    """Context switches of every thread of one process."""
    return sum(int(line.split()[1]) for status in Path(f'/proc/{pid}/task').glob('*/status')
               for line in status.read_text().splitlines() if 'ctxt_switches' in line)


def settle(peer):
    """Serve requests until the client has sent none for half a second."""
    deadline = time.monotonic() + 5
    while select.select([peer.socket, peer.image], [], [], 0.5)[0]:
        assert time.monotonic() < deadline, 'client never became idle'
        peer.step()


def assert_idle(peer, child):
    settle(peer)
    before = switches(child.pid)
    assert not select.select([peer.socket, peer.image], [], [], 2)[0], 'idle client sent a request'
    # The former 50 ms wait makes about 40 here.
    assert switches(child.pid) - before <= 2, 'closed launcher wakes without work'


# The selected executable works without sibling libbemenu or plugin files.
# Cairo/Pango remain system libraries; this is not a fully static binary.
with tempfile.TemporaryDirectory(prefix='bemenu-executable-') as directory:
    binary = Path(directory) / 'bemenu-sophia'
    shutil.copy2(root / 'bemenu-sophia', binary)
    env = dict(os.environ)
    for key in ('SOPHIA_SHELL_SOCKET', 'SOPHIA_SHELL_9P_SOCKET', 'DISPLAY',
                'WAYLAND_DISPLAY', 'WAYLAND_SOCKET', 'BEMENU_BACKEND', 'BEMENU_RENDERER',
                'SOPHIA_LAUNCH_AUTH_FD'):
        env.pop(key, None)
    symbols = subprocess.run(['nm', '--defined-only', binary], check=True,
                             capture_output=True, text=True, timeout=5).stdout
    assert not any(line.split()[-1].startswith(('sophia_shell_', 'sophia_wm_'))
                   for line in symbols.splitlines() if line.split()), 'IPC code linked'
    assert 'sophia_ns_next' in symbols and 'sophia_ss_dispatch' in symbols
    assert subprocess.run([binary, '--help'], env=env, capture_output=True, timeout=2).returncode == 0
    assert subprocess.run([binary, '--serve'], env=env, capture_output=True, timeout=2).returncode == 1
    assert subprocess.run([binary, '--unknown'], env=env, capture_output=True, timeout=2).returncode == 2
    endpoints = [{'SOPHIA_SHELL_9P_SOCKET': ''}]
    for retired in ('', '/retired'):
        endpoints.append({'SOPHIA_SHELL_SOCKET': retired})
        endpoints.append({'SOPHIA_SHELL_SOCKET': retired, 'SOPHIA_SHELL_9P_SOCKET': '/files'})
    for selection in endpoints:
        refused = subprocess.run([binary, '--serve'], env=dict(env, **selection),
                                 capture_output=True, timeout=2)
        assert refused.returncode == 1 and b'stage=connect' in refused.stderr

    auth_path = str(Path(directory) / 'auth.sock')
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(auth_path)
        listener.listen(1)
        listener.setblocking(False)
        for value in ('', '0', '2', '-1', '+3', '3x', '2147483648', '2147483647'):
            refused = subprocess.run([binary, '--serve'],
                env=dict(env, SOPHIA_SHELL_9P_SOCKET=auth_path, SOPHIA_LAUNCH_AUTH_FD=value),
                capture_output=True, timeout=2)
            assert refused.returncode == 1 and b'stage=authentication' in refused.stderr
            try:
                connection, _ = listener.accept()
            except BlockingIOError:
                pass
            else:
                connection.close()
                raise AssertionError('invalid launch descriptor reached the role socket')

    ack_errors = {'stale_ack': errno.ESTALE, 'failed_ack': errno.EIO}
    font_modes = ('slow_fonts', 'font_error', 'stop_during_fonts', 'stop_with_stuck_fonts')
    for mode in (*font_modes, 'reopen', 'image_upload', 'wrong_revision', 'startup_timeout', 'idle',
                 'stop_before_wait', *ack_errors):
        gated = mode in (*font_modes, 'stop_before_wait')
        program = root / '.artifacts/sophia-font-gate' if gated else binary
        path = str(Path(directory) / (mode + '.sock'))
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
            listener.bind(path)
            listener.listen(1)
            listener.settimeout(15)
            child = subprocess.Popen([program, '--serve'], env=dict(env, SOPHIA_SHELL_9P_SOCKET=path, **(
                                         {'BM_TEST_STOP_BEFORE_WAIT': '1'} if mode == 'stop_before_wait' else {})),
                                     stdin=subprocess.PIPE if gated else subprocess.DEVNULL,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            peer = None
            try:
                if gated:
                    assert select.select([child.stdout], [], [], 5)[0] and child.stdout.read(1) == b'F'
                    assert select.select([listener], [], [], 5)[0], 'font scan blocked the connection'
                with listener.accept()[0] as socket_peer:
                    socket_peer.settimeout(10)
                    if mode in ('stop_during_fonts', 'stop_with_stuck_fonts', 'startup_timeout'):
                        size, kind, _ = unpack('IBH', exact(socket_peer, 7))
                        assert kind == 100 and exact(socket_peer, size - 7)[6:] == b'9P2000.L'
                    if mode == 'stop_during_fonts':
                        child.terminate()
                        socket_peer.settimeout(2)
                        assert socket_peer.recv(1) == b'', '9P still open while waiting for fonts'
                        assert child.poll() is None
                        stdout, stderr = child.communicate(b'G', timeout=5)
                        assert child.returncode == 0 and not stdout and b'status=failed' not in stderr
                    elif mode == 'stop_with_stuck_fonts':
                        # The gate is never released and stdin stays open, since EOF
                        # would release it. Exit must come before Session's 2 s SIGKILL.
                        assert child.poll() is None, 'exited before the stop request'
                        started = time.monotonic()
                        child.terminate()
                        child.wait(timeout=5)
                        elapsed = time.monotonic() - started
                        # Only a scan still held by the gate waits out most of the budget.
                        assert 1.2 < elapsed < 2, f'shutdown took {elapsed:.2f} s'
                        stdout, stderr = child.stdout.read(), child.stderr.read()
                        assert child.returncode == 0 and not stdout, stderr
                        assert b'status=stopped result=0 fonts=abandoned' in stderr, stderr
                    elif mode == 'startup_timeout':
                        # Withhold the version response; the client must end its wait.
                        stdout, stderr = child.communicate(timeout=8)
                        assert child.returncode == 1 and b'status=failed' in stderr
                    else:
                        peer = Peer(socket_peer, root, wrong_revision=mode == 'wrong_revision',
                                    upload=mode in ('image_upload', 'slow_fonts'), ack_error=ack_errors.get(mode))
                        deadline = time.monotonic() + 15
                        if mode == 'stop_before_wait':
                            # The gate signals the client itself; only then can the
                            # connection end, well before Session's 2 s SIGKILL.
                            child.stdin.write(b'G')
                            child.stdin.flush()
                            try:
                                while True:
                                    assert time.monotonic() < deadline, 'stop request was lost'
                                    if select.select([peer.socket, peer.image or peer.image_listener], [], [], 1)[0]:
                                        peer.step()
                            except (EOFError, ConnectionResetError, BrokenPipeError):
                                pass
                            stdout, stderr = child.communicate(timeout=2)
                            assert child.returncode == 0 and not stdout, stderr
                            assert b'status=stopped result=0' in stderr, stderr
                            continue
                        if gated:
                            while not peer.image_ready or peer.acked != peer.sequence:
                                assert time.monotonic() < deadline, 'font scan blocked negotiation'
                                peer.step()
                                assert not peer.allocations, 'allocated before font discovery'
                            if mode == 'font_error':
                                stdout, stderr = child.communicate(b'X', timeout=3)
                                assert child.returncode == 1 and not stdout and b'stage=fonts' in stderr
                                continue
                            child.stdin.write(b'G')
                            child.stdin.flush()
                        try:
                            while not peer.finished:
                                assert time.monotonic() < deadline, '9P fixture deadline'
                                peer.step()
                        except (EOFError, ConnectionResetError, BrokenPipeError):
                            assert mode == 'wrong_revision'
                        if mode == 'idle':
                            assert_idle(peer, child)
                            # An unlimited wait still ends for an event and for a stop.
                            peer.opening(3)
                            peer.events()
                            while peer.allocations < 3:
                                assert time.monotonic() < deadline, 'opening did not wake the client'
                                peer.step()
                            assert_idle(peer, child)
                            started = time.monotonic()
                            child.terminate()
                            child.wait(timeout=5)
                            assert time.monotonic() - started < 1, 'idle client was slow to stop'
                        if mode == 'reopen':
                            assert peer.allocations == 2
                            assert peer.image_ready
                        if mode in ('image_upload', 'slow_fonts'):
                            assert peer.source_received
                        if mode in ('reopen', 'image_upload', 'slow_fonts'):
                            child.terminate()
                        stdout, stderr = child.communicate(timeout=5)
                        if mode == 'wrong_revision':
                            assert child.returncode == 1 and b'status=failed' in stderr
                            assert b'status=negotiated' not in stderr
                        elif mode in ack_errors:
                            assert child.returncode == 1 and peer.allocations == 2, stderr
                            assert stderr.count(b'status=negotiated revision=10 epoch=11 wire=9p') == 1
                            assert stderr.count(b'status=failed stage=service wire=9p') == 1
                            stale = int(mode == 'stale_ack')
                            assert f'phase=3 stale={stale} epoch=11'.encode() in stderr, stderr
                        else:
                            assert child.returncode == 0, stderr
                            assert stderr.count(b'status=negotiated revision=10 epoch=11 wire=9p') == 1
                            assert b'status=failed' not in stderr
                    assert not stdout
            finally:
                if peer is not None:
                    peer.close()
                if child.poll() is None:
                    child.kill()
                    child.communicate(timeout=5)
print('bemenu_executable private_9p=pass openings=2 startup_timeout=pass font_gate=pass idle=pass stop_race=pass ipc_linked=false native=false')
