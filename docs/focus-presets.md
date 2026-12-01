# 专注模式预设（API 1）

专注页由播放器打开/关闭，底部播放栏始终由播放器控制。背景、绘制、动画和播放栏主题都可由可选的本地预设提供。不安装预设时只显示静态曲名，不加载预设脚本、样式或启动音频分析。音源插件和视觉预设分别发现，互不依赖。

在 **EXE 同目录** 安装以下文件；桌面版会在目录变动稳定后自动更新（通常约 2 秒）。编辑当前预设的 JS/CSS 会重新挂载，不刷新播放器页面或中断音乐。移走整个预设目录即卸载，当前预设回退为「简洁」；重新放回后恢复选择。目录 id 使用小写字母、数字或连字符，最长 63 字符，不以连字符开头或结尾。仅安装可信代码：预设脚本在播放器界面内执行，不是沙箱。

```
plugins/my-theme/VERSION   # 整个包的发布版本，例如 1.0.0（不要放进 focus/）
plugins/my-theme/focus/
  preset.ini    # UTF-8，两行：api=1、name=预设名称
  style.css     # 可以为空
  preset.js
```

可选的 `plugins/my-theme/page/settings.html` 会在「设置 → 插件」提供独立配置页。沙箱通信、偏好读写和热更新见[自定义配置页](source-plugins.md#自定义配置页桌面可选)。

宿主只注册 API 版本匹配且文件齐全的包。用户第一次打开时默认使用按 id 排序的第一个预设；在顶部选择器切换预设或「简洁」，选择会保存在本地。新预设加载完成后，旧画面会淡出；开启系统「减少动态效果」时跳过动画。指定的预设被卸载、脚本或样式加载失败、挂载或更新抛错时回到简洁模式。

`preset.js` 是经典脚本。在脚本执行期间把同步工厂赋给 `document.currentScript.mountFocus`。脚本只负责注册；不要在脚本顶层修改页面或启动计时器。示例：

```js
document.currentScript.mountFocus = ({ root, background, renderCover }) => {
  const heading = document.createElement('h2');
  root.append(heading);
  return {
    update({title}) {
      heading.textContent = title;
      renderCover(background);
    }
  };
};
```

- `root`：专注页内容挂载点；`background`：覆盖全窗的背景挂载点（定位、模糊等由预设 CSS 决定）。`renderCover(element)` 使用宿主校验过的当前封面，支持回退图标。
- `update({title, playing, progress})`：必需。`progress` 为 0–1；不在此回调内重建播放器或控制音源。
- `requestLevels(true/false)`：按需订阅/取消当前歌曲的低、中、高频能量。返回对象可实现 `levels([bass, mid, high])`，各值 0–100；`null` 表示播放引擎当前无法分析；此时应让动画静止。没有订阅时不启动分析。宿主在暂停、页面隐藏或系统减少动态效果时停止订阅。桌面窗口最小化或收起到托盘时，原生宿主也会立即停止分析并移除分析滤镜，不影响后台播放；恢复窗口后，仅当仍在播放且预设订阅时继续分析。预设可在恢复后的 `update` 中重新订阅。
- 需要频谱的预设可传 `requestLevels(true, {spectrum:true})`，在 `levels([bass, mid, high], spectrum)` 的第二个参数接收 128 个 0–100 的绝对频带电平，按约 35 Hz 到 18 kHz 从低到高排列。数据来自 libmpv 解码后的音频：在均衡器之后分频，分别测量左右声道的均方根，再合并能量。仅在请求频谱时测量额外的 128 个频带。分析不读取麦克风、进程输出或系统混音，也不重新打开音源；调节播放音量不会改变测量值。旧宿主只传第一个参数。
- `reduceMotion`：系统动态效果偏好（MediaQueryList）。`signal`：本次挂载的 AbortSignal，可传给事件监听。`dispose()` 可选，用来停止动画帧、定时器和其他资源。预设可返回 `exitFadeMs`：队列结束、无当前歌曲时，宿主移除 `#focusView.playing` 并短暂保留最后画面再关闭（最多 2 秒）；手动退出会直接开始宿主的退场动画，不等待预设淡出。
- 样式表仅在当前预设激活时生效。用 `body[data-focus-preset="my-theme"]` 限定标题栏和播放栏等全局选择器。不要接管原播放控件。切换或退出时宿主撤销订阅、卸载样式并清空两个挂载点。

音频回归：配置 `-DNICOMUSIC_FOCUS_TESTS=ON` 并构建后，用 `python tests/focus_audio.py <NicoMusicFocusTest.exe>` 验证无声卡输出的分析、电平与原始 PCM 一致性；`python tests/desktop_playlists.py <NicoMusic.exe> --spectrum` 验证静音播放网络流时的桌面频谱。

内置的可选预设：
- [黑胶与极光](../plugins/vinyl/focus)：唱盘、唱针与音频驱动的极光丝带。
- [环形声谱](../plugins/wavehalo/focus)：圆形封面持续旋转，光条从右上角开始顺时针对应 128 段真实频谱。每条独立向内外伸缩，邻域频率对比突出窄峰，减去当帧公共底量，不用音量增量或随机数模拟节拍。播放或恢复时光条淡入（`fadeInMs`）；暂停或队列结束时淡出（`fadeOutMs`），封面不参与淡出。播放中缺少实时数据时，光条收回到基础长度；旧版三频宿主降级为宽频带响应。
  - 参数集中在 `plugins/wavehalo/focus/preset.js` 开头的 `tuning` 对象，不读取旧面板保存的值。编辑运行目录中的该文件并保存即可热重载，不需要重启或重新编译。`attack` / `release` 为上升和回落时间（毫秒）。
  - 光条和泛光共用封面对比色：从当前已解码的封面逐级缩小至一个平均色，按其亮度与各通道的色差计算对比色，不使用固定色表。切歌时保留原配色直到新图就绪，忽略过期加载；不单独请求封面，也不读取跨域像素；无封面或加载失败时回退为白光。达到「低音提亮阈值」后只增强光条与同色泛光，不随节拍换色。`bassBrightness` 控制提亮强度（0–200%，100 保留原效果，0 不提亮）。`brightenMs` 控制提亮时间（毫秒，0 表示立即提亮）；低于阈值 8 个百分点后，280 ms 内恢复原亮度。
