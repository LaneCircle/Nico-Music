# NicoMusic Android

安卓端与桌面端共用 `src/resolvers/` 里的解析器；这些解析器在 Windows 上编译成
独立 exe（插件用），在安卓上编译进 `libnicomusic.so` 由 Kotlin 直接调用。

## 本机依赖（不入库）

- **Android NDK 27.x**：`~/Android/Sdk/ndk/27.2.12479018`
- **libmpv for Android**：从 mpv-android 的 release APK 提取

  ```bash
  curl -L -o mpv.apk https://github.com/mpv-android/mpv-android/releases/download/2026-09-17/app-default-arm64-v8a-release.apk
  python3 -c "import zipfile; zipfile.ZipFile('mpv.apk').extractall('.')"
  # 需要 include/mpv/client.h 与 lib/arm64-v8a/*.so
  ```

  目录结构约定：

  ```
  ~/Android/mpv/
  ├─ include/mpv/client.h
  └─ lib/arm64-v8a/{libmpv.so, libav*.so, libswresample.so, libswscale.so, libc++_shared.so}
  ```

  这是 mpv-android 的 **GPL** 构建；对外分发时要一并提供源码获取方式。

## 编译原生库

```bash
bash scripts/build-android-native.sh          # 默认 arm64-v8a / API 26
# 产物：build/android/arm64-v8a/libnicomusic.so
```

`libnicomusic.so` 导出两类 JNI 入口：

- `Java_com_nicomusic_NativeHttp_get`（实现位于 `src/resolvers/http_android.cpp`，
  转发到 Java 侧同名静态方法）
- `Java_com_nicomusic_NativePlayer_*`（`src/android/mpv_jni.cpp`）
