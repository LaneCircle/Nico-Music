"""Desktop/WebView2 fixture: python tests/desktop_playlists.py path/to/NicoMusic.exe --equalizer"""
def exercise(profile, js, cdp, until):
    config = profile / 'equalizer.ini'
    def click(value):
        js(f"document.querySelector('#eqDialog input[type=radio][value={value}]').click()")
    def accepted(mode):
        return config.exists() and config.read_text().split()[0] == mode and js("$('eqError').hidden")
    def choose(value, expected=None):
        click(value)
        mode = expected or value
        until(lambda: accepted(mode))
        visible = js("['eqHint','eqPreamp','eqBands','eqReset'].map(id=>$(id).getClientRects().length > 0)")
        assert visible == [mode == 'custom'] * 4, (mode, visible)
        assert js("$('eqLibrary').hidden") == (mode == 'custom')
    def key(key, vk):
        for kind in ('keyDown','keyUp'):
            cdp('Input.dispatchKeyEvent', dict(type=kind, key=key, code=key, windowsVirtualKeyCode=vk))
    assert js("""(() => {
        const eq = $('eqButton'), next = $('next').getBoundingClientRect(), rect = eq.getBoundingClientRect();
        const play = $('toggle').getBoundingClientRect(), row = eq.parentElement.getBoundingClientRect();
        return $('next').nextElementSibling === eq && eq.querySelector('svg') && !eq.textContent.trim() &&
            rect.left >= next.right && Math.abs(rect.top - next.top) < 1 &&
            Math.abs((play.left + play.right) - (row.left + row.right)) < 2 &&
            !$('settings').contains($('eqMode')) && !$('settingsTabEqualizer');
    })()""")
    js("$('eqButton').focus(); $('eqButton').click()")
    until(lambda: js("$('eqDialog').matches(':modal') && !$('settings').open && !$('eqMode').disabled && $('eqPresets').children.length===18"))
    assert js("""$('eqMode').querySelector(':checked').value==='off' && $('eqControls').hidden &&
        $('eqBands').children.length===10 && [...$('eqPresets').children].every(label=>/^[\u4e00-\u9fff]+$/.test(label.textContent))""")
    js("send('play 0')")
    until(lambda: js("state.playing && state.duration>=23"))
    js("send('pause'); send('seek 7')")
    until(lambda: js("state.paused && state.elapsed===7"))
    for preset in js("[...$('eqPresets').querySelectorAll('input')].map(r=>r.value)"):
        choose(preset)
    choose('rock')
    assert js("$('eqButton').title==='均衡器：摇滚' && $('eqPresets').querySelector(':checked').value==='rock'")
    choose('off'); choose('preset', 'rock')
    js("$('eqPresets').querySelector(':checked').focus()"); key('ArrowRight', 39)
    until(lambda: accepted('ska'))
    choose('custom')
    assert js("Number($('eqBand600').value)===0 && Number($('eqPreamp').value)===12 && $('eqReset').disabled")
    before = config.read_text()
    js("$('eqBand600').value=-2.3; $('eqBand600').dispatchEvent(new Event('input'))")
    assert js("$('eqBand600').getAttribute('aria-valuetext')==='-2.3 dB'")
    assert config.read_text() == before
    js("$('eqBand600').dispatchEvent(new Event('change'))")
    until(lambda: '-2.3' in config.read_text())
    js("$('eqPreamp').value=8; $('eqPreamp').dispatchEvent(new Event('input')); $('eqPreamp').dispatchEvent(new Event('change'))")
    choose('off'); choose('custom')
    assert js("Number($('eqBand600').value)===-2.3 && Number($('eqPreamp').value)===8 && state.paused && state.elapsed===7")
    js("location.reload()")
    until(lambda: js("document.querySelector('#eqMode :checked')?.value==='custom'"))
    assert js("""$('eqButton').hasAttribute('data-enabled') &&
        getComputedStyle($('eqButton').querySelector('circle')).fill === 'rgb(113, 109, 118)'""")
    js("$('eqButton').focus(); $('eqButton').click()")
    assert js("Number($('eqBand600').value)===-2.3 && !$('eqReset').disabled")
    cdp('Emulation.setDeviceMetricsOverride', dict(width=390, height=510, deviceScaleFactor=1, mobile=False))
    assert js("""(() => { const body=$('eqDialog').querySelector('.eqBody'), bands=$('eqBands');
        return body.scrollWidth<=body.clientWidth && getComputedStyle(bands).gridTemplateColumns.split(' ').length===5 &&
            getComputedStyle($('eqBand600')).writingMode==='vertical-lr'; })()""")
    js("$('eqPreamp').focus()"); key('Delete', 46)
    until(lambda: config.read_text().split()[1]=='12.0' and '-2.3' in config.read_text())
    js("$('eqBand600').dispatchEvent(new MouseEvent('dblclick'))")
    until(lambda: js("$('eqReset').disabled") and config.read_text().split()[1:] == ['12.0'] + ['0.0'] * 10)
    js("$('eqPreamp').value=4; $('eqPreamp').dispatchEvent(new Event('input')); $('eqReset').click()")
    assert js("Number($('eqPreamp').value)===12 && $('eqReset').disabled")
    choose('off')
    assert js("""getComputedStyle($('eqPresets')).gridTemplateColumns.split(' ').length===3 &&
        $('eqLibrary').scrollWidth<=$('eqLibrary').clientWidth""")
    cdp('Emulation.clearDeviceMetricsOverride', {})
    choose('rock')
    backup = config.with_suffix('.bak')
    config.rename(backup); config.mkdir()
    try:
        click('pop')
        until(lambda: js("!$('eqError').hidden && $('eqPresets').querySelector(':checked').value==='rock'"))
    finally:
        config.rmdir(); backup.rename(config)
    choose('off')
    assert js("""$('eqControls').hidden && state.index===0 && !$('eqButton').hasAttribute('data-enabled') &&
        getComputedStyle($('eqButton').querySelector('circle')).fill === 'none' &&
        getComputedStyle($('eqButton').querySelector('circle')).stroke === 'rgb(113, 109, 118)'""")
    js("$('eqDialog').querySelector('.close').click()")
    assert js("!$('eqDialog').open && document.activeElement===$('eqButton')")
    print('OK: Chinese preset grid, keyboard selection, bypass/recall, custom resets, persistence and narrow layout')
