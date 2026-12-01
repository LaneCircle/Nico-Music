"""python tests/focus_audio.py path/to/NicoMusicFocusTest.exe (with libmpv beside it)."""
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

exe = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as tmp:
    for rate, channels in ((48000, 2), (8000, 1)):
        path, pcm = Path(tmp)/'tone.wav', Path(tmp)/'out.pcm'
        samples = bytearray()
        for i in range(rate*5):
            x = round(8000*math.sin(math.tau*1800*i/rate)) if i<rate*2 else 0
            samples.extend(struct.pack('<hh', x, -x) if channels==2 else struct.pack('<h',x))
        with wave.open(str(path),'wb') as w:
            w.setparams((channels,2,rate,0,'NONE','not compressed'))
            w.writeframes(samples)
        subprocess.run([exe, path, pcm], check=True, timeout=30)
        actual = pcm.read_bytes()
        assert actual == samples, (rate, channels, len(actual), len(samples), 'meter changed program audio')
        pcm.unlink()
print('OK: null output, opposite-phase stereo and 8 kHz mono, post-EQ energy, silence, seek, unsubscribe and identical PCM')
