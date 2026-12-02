# 待办与已知缺口

记录已经决定「以后再做」的东西，避免重复讨论。当前版本的功能范围见 `README.md`，
踩坑记录见 `NOTES.md`。

## 一、功能待补

### 1. 在线搜索（用户已确认：以后做）

现在主搜索框是**本地过滤**（`ui/scripts/app.js` 里对曲库的 `title + url` 做
`includes`），PC 端也是同一份代码。PC 上的"搜网络"其实是在内嵌的音源网页里搜。

两条路线，建议 A：

| | 做法 | 代价 | 体验 |
|---|---|---|---|
| **A** | 原生搜索结果页，直接调各源搜索 API | 400–600 行 | 统一、点一下入库 |
| B | 内嵌音源官网，用户在网页里自己搜 | 小（复用 LoginActivity 思路） | 割裂，要复制链接回来贴 |

先做网易云（`api/search/get`，一个 GET），跑通后再照搬到 QQ 音乐
（`fcg_search`）。B 站要 `wbi` 签名，5sing 用现成的 appkey 体系。

### 2. 下载 / 离线

让 PC 或手机把歌曲存成本地文件，配合"手机没有网也能听"。

- 手机端下载：解析出直链后用 libmpv 落盘（`--o=` 或者自己收字节流），
  需要处理断点续传、存储权限（Scoped Storage 用 MediaStore）
- 与"PC 导出离线包"方案可以合并：PC 端做成导出 zip，手机端导入
- 注意版权：只适合自用

### 3. 频谱可视化

桌面用 WASAPI 回环取采样，安卓没有对应物：

- libmpv 的 `opensles` 不暴露 audio session id，接不上 `Visualizer`
- 绑全局混音（session 0）需要 `RECORD_AUDIO` 权限，国产 ROM 成功率低

暂定不做。要做优先顺序：包装 AO 自己喂分析器（准，工作量大）→
`RECORD_AUDIO` + Visualizer（省事，权限可疑）。

### 4. 音频焦点与耳机拔出 —— 已实现，待实测

代码已落地（`Session.kt`），行为约定：

| 事件 | 反应 |
|---|---|
| `AUDIOFOCUS_LOSS`（其他 App 占用） | 暂停，不自动恢复 |
| `AUDIOFOCUS_LOSS_TRANSIENT`（来电/导航） | 暂停，事件结束后自动恢复 |
| `LOSS_TRANSIENT_CAN_DUCK`（通知音） | 音量压到 1/4，结束后复原，不中断 |
| `AUDIOFOCUS_GAIN` | 撤销压低；临时打断过的继续播放 |
| `ACTION_AUDIO_BECOMING_NOISY`（拔耳机/蓝牙断开） | 暂停并推送状态 |

已验证：`requestAudioFocus` 返回 GRANTED，播放正常。
**未实测**：来电/其他 App 抢占、拔耳机断开（adb 注入造不出这些场景，
需要人工验证一次）。

### 5. 歌单文件互传（.nicomix）

桌面端已支持导出/导入 `.nicomix`，手机端还没接：`mix-export` / `mix-import` /
`mix-open` / `mix-cancel` 都需要 SAF 文件选择器。

### 6. 移动端交互补齐

共享 UI 是桌面优先的，手机上还有这些没适配：

- `hover` 才出现的按钮 → 触摸上永远看不到
- 右键菜单 → 应该映射成长按
- 拖拽排序（`track_order.js`）用的是 HTML5 Drag & Drop，**移动端 Chromium 不支持**，
  需要改成 pointer 事件
- 双击播放 → 手机上应改成单击

### 7. 其他小项

- shuffle 只做了不重复洗牌，桌面端的"随机播放队列"还有队列展示等细节
- 设置页里的插件版本号、图标在安卓端是空的
- Cookie 目前明文存在应用私有目录（0600），可换成 Android Keystore 包装

## 二、发布与分发

### 版本号

`android/app/build.gradle.kts` 里 `versionCode = 1` 是写死的。正式发版前应改成
每次递增（例如由 git 提交数或 `local.properties` 注入），否则系统里看不出新旧。

### 签名（重要）

- 密钥库：`android/keystore/nicomusic-release.jks`
- 口令：`android/keystore.properties`
- 两者都在 `.gitignore` 里，**只存在于本机**，务必单独备份
- 丢失 = 无法覆盖升级，所有人必须卸载重装（曲库会清空）

### 分发给朋友

1. 直接发 `app-release.apk`（34MB）——QQ/网盘/微信（微信会拦 apk，需改后缀）
2. 或让电脑起一个局域网 HTTP 服务，手机浏览器下载
3. MIUI 需要允许"安装未知应用"，首次安装不能用 adb（除非开 USB 安装）

## 三、已验证 / 未验证清单

| 项目 | 状态 |
|---|---|
| 四源解析（B 站/网易云/QQ/5sing） | ✅ 真机验证 |
| 播放、进度、切歌、音量 | ✅ |
| 后台播放 + 通知栏 | ✅ `dumpsys media_session` 确认 |
| 均衡器 | ✅ `af` 属性确认 |
| 歌单批量导入 | ✅ 30 首入库 |
| 撤销/重做 | ⚠️ 逻辑实现，未在 UI 上点过 |
| 应用内登录 | ⚠️ 页面能打开，未真正登录验证 |
| 蓝牙耳机出声 | ⚠️ 理论可用，未实测 |
| 蓝牙耳机按键 | ⚠️ 走 MediaSession，未实测 |
| 来电/其他 App 抢占音频 | ⚠️ 已实现（焦点申请已验证），打断场景未实测 |
| 耳机拔出 / 蓝牙断开自动暂停 | ⚠️ 已实现，未实测 |
