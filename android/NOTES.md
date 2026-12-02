# Android 端施工笔记

这份文档记录的是**踩过的坑和验证方式**，不是设计文档。设计在 `README.md`，代码结构在各文件的注释里。

## 环境

| 组件 | 位置 | 备注 |
|---|---|---|
| Android SDK | `~/Android/Sdk` | `sdkmanager` 装，解压后**没有可执行位**，要 `chmod +x bin/*` |
| NDK | `~/Android/Sdk/ndk/27.2.12479018` | 2GB |
| Gradle | `~/Tools/gradle-8.9` | 同样要 `chmod +x bin/gradle` |
| libmpv | `~/Android/mpv` | 从 mpv-android 的 arm64 APK 提取 |
| Windows adb | `C:\Users\<user>\AppData\Local\Temp\pt\platform-tools` | WSL 看不到 USB 设备，必须用 Windows 侧的 adb |

**Maven 源**：官方 `repo1.maven.org` 在这里只有 1.7KB/s，`dl.google.com/maven` 20KB/s。
阿里云 `maven.aliyun.com/repository/{google,public}` 和腾讯
`mirrors.cloud.tencent.com/nexus/repository/maven-public/` 能到 2MB/s，已在
`android/settings.gradle.kts` 里优先配置。

**GitHub 下载**：直连 release 资产约 20KB/s，`https://ghfast.top/<原始URL>` 约 250KB/s。

## 真机（Redmi Note 9 Pro / MIUI / Android 12）

1. **首次安装**：`adb install` 报 `INSTALL_FAILED_USER_RESTRICTED`。MIUI 的
   「USB 安装」开关在开发者选项里，且**要登录小米账号 + 插 SIM 卡**才能开。
   绕过办法：把 APK 推到 `/sdcard/Download/`，让用户手动点安装。
   **一旦手动装过一次，后续 `adb install -r` 就能直接覆盖**，不用再点。
2. **adb 注入点击不可用**：`input keyevent` 报 `INJECT_EVENTS` 权限错误，
   同样受「USB 调试（安全设置）」限制。所以**不能靠 adb 点屏幕**。
   → 解决办法是把测试入口做进 App（我们加了 `ACTION_SEND`，见下）。
3. **推送的 APK 不进 MIUI 的「安装包」列表**：需要
   `am broadcast -a android.intent.action.MEDIA_SCANNER_SCAN_FILE -d file:///sdcard/Download/x.apk`
   才会被索引；或者直接用 `content://media/external/file/<id>` 拉起安装器。
4. **截图**：`adb exec-out screencap -p > out.png`，屏幕睡着时是**全黑**，
   先确认 `dumpsys power | findstr mWakefulness` 是 `Awake`。

## 调试手法（点不了屏幕时怎么验证）

- **把入口做进 App**：`ACTION_SEND` 接收分享链接 → 直接触发"入库并播放"。
  这既是正经功能，也是唯一能远程驱动整条链路的办法。
  ```bash
  adb shell am start -a android.intent.action.SEND -t text/plain \
    --es android.intent.extra.TEXT "https://www.bilibili.com/video/BV1GJ411x7h7" \
    -n com.nicomusic/.MainActivity
  ```
- **调试入口**：debug 版接受 `cmd:<协议消息>` 的分享文本，直接喂给原生会话，
  这样没有点击权限也能驱动任意命令：
  ```bash
  adb shell am start -a android.intent.action.SEND -t text/plain \
    --es android.intent.extra.TEXT "cmd:source-credential 1 netease status" \
    -n com.nicomusic/.MainActivity
  ```
- **`exported=false` 的 Activity 不能被 adb 直接启动**（会抛 SecurityException），
  测试要走 App 自己的入口。
- **看 WebView 和控制台**：`adb logcat -d -s NicoMusic:* NicoMusicSession:* AndroidRuntime:E`
- **看 mpv**：`adb logcat -d -s NicoMusicMpv:*`（事件线程会把 log 转进来）

## 构建环境坑

- **JDK 必须是带 jlink 的完整 JDK**：系统那个 `java-21-openjdk-amd64` 没有
  `bin/jlink`，一旦编译 Java 源码（不是纯 Kotlin）就报
  `JdkImageTransform ... jlink executable does not exist`。
  用 `JAVA_HOME=$HOME/Tools/jdk-21.0.10`。
- **AGP 8 默认关闭 BuildConfig**：代码里用 `BuildConfig.DEBUG` 要在
  `app/build.gradle.kts` 加 `buildFeatures { buildConfig = true }`。

## 已踩的技术坑

### 1. WebView 只能主线程调用
在工作线程里 `evaluateJavascript` 直接 `FATAL EXCEPTION`。
所有回投必须 `web.post { ... }`。

### 2. mpv 读不到安卓的系统 CA
现象：`[curl] error: SSL peer certificate ... not OK`，表现为**一直"载入中"**。
- 系统证书在 `/system/etc/security/cacerts`，是散装文件，mpv 用不了
- 随包附 `assets/cacert.pem`，首次启动拷到 `filesDir`，然后
  `set tls-ca-file "<path>"`
- ⚠️ 选项名是 **`tls-ca-file`**，不是 `ca-bundle`（后者会被 mpv 拒绝，日志里
  只有一句 `mpv rejected`）

### 3. 音频输出不能选 `audiotrack`
`audiotrack` 是 mpv-android **自己实现**的 AO，依赖他们的 Java 层：
`[ao/audiotrack] error: No Java virtual machine has been registered`。
改用 libmpv 内置的 **`opensles`**（libmpv.so 的 NEEDED 里就有 libOpenSLES.so）：
`mpv_set_option_string(mpv, "ao", "opensles")`。

### 4. `loadfile` 是异步的，失败只能从事件看
命令返回 0 不代表加载成功。必须跑 `mpv_wait_event` 线程，把
`MPV_EVENT_LOG_MESSAGE` / `END_FILE` / `FILE_LOADED` 转到 logcat，
否则只能看到"界面一直载入中"，无从下手。

### 5. mpv 会自动尝试 yt-dlp
遇到 `.m4s` 之类的直链会尝试 `[ytdl_hook]`，在安卓上找不到 Python 会报错。
启动时 `set ytdl no`。

### 6. 均衡器要复用桌面的实现，命令是 af add / af remove
`src/audio/equalizer.cpp` 只有 `save()` 用了 Win32（原子替换），改成直接写入后
即可编进安卓库。应用滤波图的命令与桌面一致：

```
af remove @nicomusic-eq      # 先移除同名滤镜，避免叠加
af add "<filter graph>"      # 桌面 player.cpp 也是这么做的
```

⚠️ 不要用 `af set` / `af clr`，在这个 libmpv 上会报
`Command af: required argument value not set`。

预设 id 来自 VLC 数据集：flat / classical / club / dance / fullbass /
fullbasstreble / fulltreble / headphone / largehall / live / party / pop /
reggae / rock / ska / soft / softrock / techno，另有 `custom` 与 `off`。

### 7. 桌面窗口栏要按平台隐藏
`ui/` 是桌面和手机共用的，垫片在文档起始处给 `<html>` 加
`platform-android` class，共享样式里用 `html.platform-android .windowBar{display:none}` 隐藏。

## 验证清单

```bash
# 1. 编译原生库
bash scripts/build-android-native.sh

# 2. 打包
cd android && gradle :app:assembleDebug

# 3. 安装（首次需手动）
adb install -r app/build/outputs/apk/debug/app-debug.apk

# 4. 跑起来看日志
adb shell am start -n com.nicomusic/.MainActivity
adb logcat -d -s NicoMusic:* NicoMusicMpv:* AndroidRuntime:E

# 5. 驱动一条完整链路
adb shell am start -a android.intent.action.SEND -t text/plain \
  --es android.intent.extra.TEXT "<任意支持的链接>" -n com.nicomusic/.MainActivity

# 6. 截图
adb exec-out screencap -p > shot.png
```

## 发布签名

- 密钥库：`~/nicomusic-release.jks`（别名 `nicomusic`）
- 口令：`android/keystore.properties`（权限 600，已在 .gitignore 里）
- **这两样丢了就再也无法覆盖安装升级**，只能让所有人卸载重装。务必单独备份。

```bash
# 出包
cd android && gradle :app:assembleRelease
# 产物
app/build/outputs/apk/release/app-release.apk
# 验签
$ANDROID_HOME/build-tools/35.0.0/apksigner verify --print-certs <apk>
```

⚠️ 签名与调试版不同，**从 debug 换到 release 必须先卸载**（会清掉曲库与
localStorage 里的歌单/收藏）。

## 当前已知缺口

- 手机端**没有登录态**：QQ/网易云 VIP 曲目会 `auth_required`；B 站、5sing 匿名可用
- 均衡器 / 频谱 / 专注模式 / 插件设置页的命令还没接
- 频谱（levels）暂返回 null，共享 UI 会隐藏频谱
- 歌单导入的 UI 确认流程需要用户从"添加链接"入口发起，自动化无法模拟
