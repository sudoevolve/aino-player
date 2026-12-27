# aino Android 播放器

播放器使用 [aino 的 Android 后端](https://github.com/sudoevolve/aino/tree/main/android)。`src/android_main.cpp` 通过 `AINO_ANDROID_MAIN` 和 `aino::Window` 启动，与桌面共用 `src/ui.hpp`、`src/business.hpp` 和音频管线。页面、弹窗、导航、触摸交互均由 aino 实现。Java 负责系统宿主、官方输入法桥、文件选择、网络、剪贴板写入、音频焦点和系统媒体会话。

## 构建调试包

在仓库根目录运行，使用 Python 3.10+、JDK 17+ 和 Android SDK。设置 `JAVA_HOME`、`ANDROID_HOME`。建议安装 SDK Platform 35、Build Tools 35.0.0、NDK 27.2.12479018、CMake 3.22.1 和 Ninja。也可通过 `ANDROID_NDK_HOME` 指定 NDK 26+ 的目录。

```sh
python android/build_apk.py --doctor
python android/build_apk.py
```

- 工程配置见 `android/project.json`，使用 aino 的 Python、CMake 和 SDK 打包流程，无需 Gradle。默认构建 `arm64-v8a`，运行环境为 Android 10（API 29）及以上。
- 每次生成一个 ABI 的 `android/build/aino-player.apk`，使用本机 Android 调试密钥签名并校验。可通过 `--abi x86_64` 或 `--abi armeabi-v7a` 更换目标。构建其他 ABI 前请另存要保留的包。
- 首次构建下载并校验 FreeType 2.13.3 以及 OkHttp、Okio 和 Kotlin 标准库。后者是网络依赖。可将 `AINO_FREETYPE_DIR` 指向已解压的 FreeType 源码。网络库缓存位于 `android/build/deps`。
- `--doctor` 只检查本地工具链。正常构建不安装 APK。调试签名与已安装版本不一致时无法覆盖安装，卸载会清空应用私有资料，请先备份。

- [内置 LX 脚本的构建说明](../docs/BUILDING.md#内置-lx-脚本)列出了固定版本和离线构建方式。

## 安装预览版

在 [GitHub Releases](https://github.com/sudoevolve/aino-player/releases/latest) 下载文件名以 `android-arm64-preview.apk` 结尾的安装包，适用于 Android 10 及以上的 ARM64 设备。可对照同一发布页的 `SHA256SUMS.txt` 检查文件。

发布工作流使用临时调试签名。不同构建之间或和本地调试包之间可能无法覆盖安装。卸载会删除应用私有目录中的配置、下载与导入的音乐，请先导出资料库，并另存需要保留的文件。

## 横屏与分屏

- 以扣除系统栏、开孔后的可用区域为准。宽度大于高度且至少为 480 dp 时进入横屏布局。高度达到 500 dp 后保留侧边导航，同时增加页头空间。
- 发现页内容宽度达到 560 dp 时，左侧显示漫游电台、每日推荐和热搜，右侧是歌单封面网格，两栏可以分别滑动。
- 导航右侧有至少 720 dp 时，打开歌词或待播清单仍可在左侧浏览、搜索和切换页面。更窄的窗口一次显示一个面板，点关闭或使用返回键即可回到列表。

## 使用与数据

- 界面给状态栏、屏幕开孔与系统手势区留出空间。手机竖屏使用底部导航。横屏将导航移到左侧，播放控制与进度合并在一条 64 dp 高的底栏内。窄横屏将进度条放到歌名下方。列表支持滑动和轻触停滚。点歌曲菜单可收藏、下载或播放相似歌曲，点「多选」可批量操作，返回键逐层关闭菜单和面板。队列可查看推荐来源并停止电台。「发现 → 汽水」可按主题选歌。已内置[六源合一 LX v1.7.5](../providers/README.md#汽水)，首次启动自动加入订阅。在「订阅管理 → 已订阅」可更新或退订，在「添加链接」可导入其他可信脚本。
- 「音源 → 第三方音源」可设置智能切换。关闭后可点「排序」将指定源置顶。系统默认网络变化时会清除上一网络的测速、失败记录和冷却。
- 动画帧率由 aino 跟随屏幕刷新率。启动窗口超过 220 万像素时，按面积缩小 CPU 绘制缓冲，单边比例最低为原尺寸的 75%。界面逻辑尺寸和触摸位置保持一致。
- 网易云和 QQ 音乐可从「设置」的账号页或「音源 → 自带接口」打开连接面板。仅支持手动输入本人账号的有效 Cookie，点「验证并连接」后尝试读取歌单，读取成功才保存。账号信息有效时，空歌单列表会显示「0 个歌单」。已保存的账号连接失败后，在「设置 → 账号」或「歌单」页点「重试」即可重新读取。切换账号失败或取消时保留原账号。读取歌单成功不代表拥有会员或播放权限。登录信息以明文保存在应用私有配置中，开启 WebDAV 登录信息同步后也会同步。Android 暂无官方 App 授权登录，汽水 LX 脚本不提供账号登录。
- 轻点底栏歌名打开歌词。滑动歌词后暂停自动跟随约四秒，点有时间标记的歌词可定位。点「校准 → 选择 LRC」可从系统选择器直接应用本地歌词。
- 系统选择器导入的文件和文件夹会复制到应用私有目录，请预留空间。原始目录后续的改动不会同步到副本。下载和资料库备份可通过系统选择器另存。
- 沿用旧安卓工程的包名 `com.aino.player` 及 `files/aino-player` 资料库与音源目录。没有 `config.ini` 时尝试读取旧版 `aino_prefs` 中的主题、音质、播放模式、平台、选源和账号设置。旧版下载目录中的文件不会自动搬移。
- MP3、FLAC、WAV 网络音频支持边读边解码。其他格式可能需要完整下载后交给 MediaCodec，实际格式支持取决于系统。媒体按钮和通知控制与应用内共用同一队列。前台播放服务依赖播放器进程，系统终止进程后不会独立继续播放。

This software is based in part on the work of the FreeType Team.
