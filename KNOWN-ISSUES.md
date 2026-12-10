# 已知问题 / Known issues

报告问题前请先看这里。这里列出的问题，请不要再开新 issue；有新的信息，请在对应 issue 里补充日志。

Read this before reporting. Please don't open a new issue for what is listed here; if you have
something new about one, add it with your logs to the issue named.

## 卡在首次启动（v0.1）/ First boot stuck (v0.1)

v0.1 上停在苹果 logo 或"正在首次启动 iOS"，已知有三个原因，都已在
[v0.2](https://github.com/tiann/iDroid/releases/tag/v0.2) 修复：

- Adreno GPU 上 backboardd 因为 `Metal failed to build render pipeline`（`luma_boost_lph`、需要
  `VK_EXT_attachment_feedback_loop_layout`）而 abort：#2；
- 新系统第一次启动时一直在等一个被 v0.1 删掉的系统服务：#43；
- iconservicesagent 崩溃，主屏幕没有图标：#6。

**请先卸载 v0.1**，再安装最新版本，让它重新下载并准备固件：v0.1 准备好的系统拿不到这些修复。

On v0.1, a boot that stays on the Apple logo or "Starting iOS" has three known causes, all fixed in
[v0.2](https://github.com/tiann/iDroid/releases/tag/v0.2): backboardd aborting on Adreno GPUs with
`Metal failed to build render pipeline` (#2), the first boot of a new system waiting for a daemon
v0.1 had removed (#43), and iconservicesagent crashing so the Home Screen had no icons (#6).
**Uninstall v0.1 first**, then install the latest release and let it download and prepare the
firmware again: a system v0.1 prepared does not get the fixes.

## 要多久 / How long it takes

测试手机（Adreno 840）上：下载完成后准备固件约 2 分钟，第一次启动到主屏幕约 40 秒，之后的启动不到一分钟。
第一次启动超过几分钟还没有进主屏幕，基本就是卡住了，不是还在加载：请附上日志报告。

On the test phone (Adreno 840), preparing the firmware takes about two minutes after the download,
and the first boot reaches the Home Screen in about 40 seconds; later boots take under a minute. A first
boot still short of the Home Screen after several minutes is stuck, not loading: report it with
the logs.

## 设备要求 / What a device needs

首次运行向导会检查这些；有红色项的设备目前无法运行，不需要开 issue。

The first-run guide checks these; a device with a red item cannot run iDroid for now, and needs
no issue.

| 要求 / Requirement | 说明 / Notes |
| --- | --- |
| LSE atomics | Cortex-A73/A53 一类的较老核心（如 Snapdragon 685）没有，**不会支持**：iOS 里有约一百万条这类指令，软件模拟会慢到无法使用（#17）。 / Older cores such as Cortex-A73/A53 (the Snapdragon 685's) lack them and **will not be supported**: iOS has about a million of these instructions, and doing them in software would make it too slow (#17). |
| Linux 5.13+（处理器没有 PAuth 时 5.10+） / Linux 5.13+ (5.10+ where the processor has no PAuth) | 内核版本只能靠厂商的系统更新提升，App 改变不了（#33）。 / Only a system update from the maker can bring a newer kernel; an app cannot (#33). |
| 8 GB 内存 / memory | |
| 50 GB 可用空间 / free storage | |

没有 `paca`/`pacg` 的处理器（如天玑 9500）：#68 已经去掉了这个要求，会在 v0.2 之后的下一个版本里发布（#20）。

Processors without `paca`/`pacg` (such as the Dimensity 9500): #68 removed that requirement, and
it ships in the next release after v0.2 (#20).

## GPU

| GPU | 状态 / State |
| --- | --- |
| Adreno | 大多支持：测试手机是 Adreno 840；750、825、829、830 上的首次启动问题已在 v0.2 修复。部分型号的 GPU 检查不通过（如 Snapdragon 7 Gen 4，#61） / Mostly supported: the test phone has an Adreno 840, and the first-boot problem on the 750, 825, 829 and 830 is fixed in v0.2. Some models fail the GPU check (the Snapdragon 7 Gen 4's, #61) |
| Mali | 还不支持，iOS 会改用处理器绘制（能用，但很慢）。跟踪 / Not yet: iOS draws on the processor (it works, slowly). Tracked in #28 (draft: #64) |
| PowerVR | 还不支持，同上。跟踪 / Not yet, as above. Tracked in #16 |

向导的"图形"一项显示"GPU 无法为 iOS 绘制"时，就是这种情况。希望支持某种 GPU，请在跟踪 issue 里点 👍，
或者在 [Discussions](https://github.com/tiann/iDroid/discussions/categories/ideas) 里说明，不要新开 issue。

That is the case when the guide's "Graphics" item says the GPU cannot draw for iOS. To ask for a
GPU, give its tracking issue a 👍 or write in
[Discussions](https://github.com/tiann/iDroid/discussions/categories/ideas), rather than opening
an issue.

## 签名密钥 / The signing key

项目的签名密钥不会公开：用它签名的 APK 会作为官方 App 的更新安装。调试自己的构建，请用自己的密钥签名、
用自己的包名（[TRADEMARKS.md](TRADEMARKS.md)）；官方 App 的日志不需要重新构建就能拿到（#57）。

The project's signing key stays private: any APK signed with it installs as an update over the
official app. Sign your own builds with your own key and package name
([TRADEMARKS.md](TRADEMARKS.md)); the official app's logs need no rebuild (#57).

## 怎么报告 / How to report

长按 iDroid 图标 → **设置** → **分享日志**，在问题发生后、重新打开 App 之前导出（每次启动都会覆盖日志），
然后用 [问题报告](https://github.com/tiann/iDroid/issues/new/choose) 提交并上传这个 ZIP 文件。
没有日志的报告一周后会被自动关闭。

Long-press iDroid's icon → **Settings** → **Share logs**, after the problem and before opening the
app again (each boot overwrites the log), and attach the ZIP file to a
[bug report](https://github.com/tiann/iDroid/issues/new/choose). A report without logs is closed
after a week.
