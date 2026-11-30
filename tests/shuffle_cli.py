"""python tests/shuffle_cli.py build/Release/NicoMusicCLI.exe (requires libmpv and audio output)"""
import functools
import http.server
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import wave


def verify(exe, root):
    media = root / 'media'
    media.mkdir()
    for name in 'ABC':
        with wave.open(str(media / f'{name}.wav'), 'wb') as wav:
            wav.setparams((1, 2, 8000, 0, 'NONE', 'not compressed'))
            wav.writeframes(bytes(16000))
    observed = []
    complete = threading.Event()
    lock = threading.Lock()

    class Handler(http.server.SimpleHTTPRequestHandler):
        def do_GET(self):
            with lock:
                if not observed or observed[-1] != self.path:
                    observed.append(self.path)
                if len(observed) >= 4:
                    complete.set()
            super().do_GET()

        def copyfile(self, source, output):
            try:
                super().copyfile(source, output)
            except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                pass  # The CLI exits as soon as the fourth request arrives.

        def log_message(self, *_):
            pass

    with http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Handler, directory=media)) as server:
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            profile = root / 'profile'
            profile.mkdir()
            base = f'http://127.0.0.1:{server.server_port}'
            (profile / 'library.tsv').write_text(''.join(f'{base}/{n}.wav\t{n}\t\n' for n in 'ABC'), encoding='utf8')
            env = dict(os.environ, NICOMUSIC_HOME=str(profile))
            with subprocess.Popen([exe], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, encoding='utf8') as proc:
                proc.stdin.write('repeat shuffle\nplay 1\n')
                proc.stdin.flush()
                # Do not send a status command: playback must advance while stdin is idle.
                advanced = complete.wait(15)
                output, _ = proc.communicate('quit\n', timeout=10)
            assert proc.returncode == 0 and 'NicoMusic > 随机播放' in output, output
            assert advanced, (observed, output)
            assert observed[0] == '/A.wav' and set(observed[:3]) == {'/A.wav', '/B.wav', '/C.wav'}, observed
            assert observed[3] == '/A.wav', observed  # All candidates are recent; take the oldest.
        finally:
            server.shutdown()
            worker.join()


with tempfile.TemporaryDirectory() as tmp:
    verify(Path(sys.argv[1]).resolve(), Path(tmp))
print('OK: shuffle automatically crosses rounds while waiting for CLI input')
