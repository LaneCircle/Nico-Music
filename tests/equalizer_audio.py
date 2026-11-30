"""python tests/equalizer_audio.py path/to/NicoMusicEqualizerTest.exe (with CLI and libmpv beside it)"""
import hashlib
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

engine = Path(sys.argv[1]).resolve()
cli = engine.with_name('NicoMusicCLI.exe')
freqs = [60, 170, 310, 600, 1000, 3000, 6000, 12000, 14000, 16000]
ids = 'flat classical club dance fullbass fullbasstreble fulltreble headphones largehall live party pop reggae rock ska soft softrock techno'.split()
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    env = dict(os.environ, NICOMUSIC_HOME=str(root))
    source = root / 'tone.wav'
    (root / 'library.tsv').write_text(f'{source.as_uri()}\ttone\t\n', encoding='utf8')
    def fixture(rate):
        with wave.open(str(source), 'wb') as w:
            w.setparams((1, 2, rate, 0, 'NONE', 'not compressed'))
            samples = [round(180 * sum(math.sin(math.tau * f * i / rate) for f in freqs if 2*f < rate)) for i in range(rate)]
            w.writeframes(struct.pack(f'<{rate}h', *samples))
    def run_cli(commands):
        return subprocess.run([cli], input=commands+'\nquit\n', capture_output=True, encoding='utf8',
                              env=env, check=True, timeout=10).stdout
    def render(command, rate=48000):
        pcm = root / 'out.pcm'
        pcm.unlink(missing_ok=True)
        subprocess.run([engine, command], env=env, check=True, timeout=15)
        data = pcm.read_bytes()
        assert len(data) >= rate * 2, (command, len(data))
        return struct.unpack_from(f'<{rate//2}h', data, rate//2)  # 0.25 .. 0.75 seconds
    fixture(48000)
    basis = [[complex(math.cos(t), math.sin(t)) for t in (math.tau*f*i/48000 for i in range(24000))] for f in freqs]
    def levels(data):
        return [abs(sum(x * w for x, w in zip(data, b))) for b in basis]
    raw = render('off')
    ref = levels(raw)
    assert all(a > 10000 for a in ref)
    catalog = []
    for preset in ids:
        audio = render(preset)
        # Query actual stored settings from a fresh CLI, use independent DFT on native PCM.
        text = run_cli('eq')
        curve = list(map(float, text.split('（前级及 10 段 dB） ')[1].splitlines()[0].split()))
        catalog.append(preset + ' ' + ' '.join(f'{g:.1f}' for g in curve))
        measured = [20 * math.log10(a/b) for a, b in zip(levels(audio), ref)]
        expected = [v + curve[0] - 12 for v in curve[1:]]
        assert all(abs(a-b) < 1.1 for a, b in zip(measured, expected)), (preset, measured, expected)
        if preset == 'flat': assert raw == audio
    # VLC 3.0.21 upstream table, canonicalized as ID + eleven one-decimal dB values.
    assert hashlib.sha256('\n'.join(catalog).encode()).hexdigest() == '4c5f8bdd6f5f7a95b29db953324999c52175b46b5c95b05fbf1c8e74c180aefa'
    custom = 'custom 12 0 0 0 0 -6 0 6 0 0 0'
    sample = render(custom)
    assert abs(20 * math.log10(levels(sample)[4] / ref[4]) + 6) < 0.3
    assert abs(20 * math.log10(levels(sample)[6] / ref[6]) - 6) < 0.3
    assert render('restore') == sample
    assert render('off') == raw
    assert render('custom') == sample
    before = (root / 'equalizer.ini').read_bytes()
    for bad in ('bogus', 'off extra', 'custom 12 0', custom+' 0', custom.replace('-6', '21'), custom.replace('-6', 'nan')):
        assert '提示：' in run_cli('eq '+bad)
        assert (root / 'equalizer.ini').read_bytes() == before
    fixture(8000)
    render('fulltreble', 8000)  # several control points exceed Nyquist
    (root / 'equalizer.ini').write_text('broken', encoding='ascii')
    assert '均衡器：off' in run_cli('eq')
print('OK: 18 presets measured on real PCM, flat/bypass, custom curve, persistence, invalid input and 8 kHz playback')
