# 均衡器

点击播放栏「下一首」右侧的三滑杆图标，打开均衡器选择音色。默认关闭，图标上的滑杆圆点为空心；启用音色后变为实心。切换只影响播放器输出，不改动音量、播放队列或媒体文件。可直接点击中文音色按钮试听，也可用方向键在同组音色间切换。点「原声」旁路，点「预设」返回本次界面中上次选择的内置音色。只有「自定义」显示调节面板：中线为 0 dB；拖动滑杆可试听，松开后保存；双击某个滑杆或聚焦后按 Delete，可单独复位。切换其他预设或关闭均衡器后，自定义参数仍然保留。「全部复位」将十段设为 0 dB、前级设为 +12 dB。

采用 [VideoLAN VLC 3.0.21 的 18 组预设](https://github.com/videolan/vlc/blob/3.0.21/modules/audio_filter/equalizer_presets.h)，沿用其默认中心频率（60、170、310、600 Hz，1、3、6、12、14、16 kHz）、各段增益和预设前级。自定义调节范围为 −20 至 +20 dB，步进 0.1 dB。前级使用 VLC 标尺，+12 dB 为标称单位增益；「平直」不额外放大。播放端用 libmpv/FFmpeg 的 FIR 曲线按对数频率插值，可能放大的曲线加峰值限制，不宣称与 VLC 自身的 IIR 滤波逐样本相同。

桌面和 CLI 都从音乐库同目录的 `equalizer.ini` 读取已选模式和自定义曲线（支持 `NICOMUSIC_HOME`）。配置缺失或损坏时默认关闭。

```text
eq list                          # 列出 18 组预设及 ID
eq rock                          # 选择摇滚
eq custom 12 0 0 0 0 -2 3 0 0 0 0  # 前级 +12，1 kHz -2，3 kHz +3 dB
eq off                           # 旁路，不清除自定义
eq custom                        # 恢复保存的自定义曲线
eq                               # 查看当前模式和参数
```

回归测试：配置 `-DNICOMUSIC_EQUALIZER_TESTS=ON` 后构建，将 libmpv 放在 EXE 旁，运行 `python tests/equalizer_audio.py build/Release/NicoMusicEqualizerTest.exe` 离线测量 18 条曲线；`python tests/desktop_playlists.py build/Release/NicoMusic.exe --equalizer` 验证桌面交互（临时数据目录，需先退出桌面播放器）。
