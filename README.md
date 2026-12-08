# ![WinMotion — Windows 11 窗口动效](docs/media/winmotion-cover.webp)

WinMotion 是一个适用于 Windows 11 的 [Windhawk](https://windhawk.net/) 模组。点一下减号，窗口保持比例，带着一小段拖影收向任务栏。再点一下图标，它就从那里展开。哪怕上一次动画还没走完，窗口也能从当前位置折返。

**[下载 0.3.2 源码包](https://github.com/Quasssarrrrrrrr/WinMotion/archive/cbb72a7eb8630603666e076a05e7cc951de490a3.zip)**　·　[安装方法](#安装方法)　·　[兼容情况](#兼容情况)

## 动效预览

![动效慢放示意。左侧是窗口大小随时间变化的曲线，右侧是示例窗口缩向任务栏、再从同一图标展开的过程。](docs/media/taskbar-transition.gif)

*按 0.3.2 的缩放曲线和拖影参数渲染，约 0.4 倍速循环播放。图中 275 ms 和 350 ms 是正常播放时的默认时长。*

| 操作 | 窗口如何移动 |
| --- | --- |
| 首次打开应用 | 在主窗口显示前接手时，从同一屏幕的鼠标位置附近展开。若窗口已经出现，就跳过入场动画。资源管理器的新窗口展开可在设置中单独开启。 |
| 点减号 | 默认用 **275 ms** 等比缩向任务栏图标。无法取得图标坐标时，模组会估算落点。 |
| 点任务栏图标还原 | 默认用 **350 ms** 展开。切换到已显示的窗口时，直接将它带到前台。 |
| 点 × 关闭 | 默认用 **225 ms** 收起，窗口内容先淡出。对于点 × 会隐藏到托盘的应用，可以单独开启实验性的托盘收起效果。 |

## 安装方法

1. 安装并打开 [Windhawk](https://windhawk.net/)。在 Windows 的 **设置 → 辅助功能 → 视觉效果** 中打开 **动画效果**。
2. 打开[完整模组源码](mods/winmotion-explorer-trail.wh.cpp)，点文件右上方的 **Copy raw file**。如果已经下载源码包，解压后用记事本打开 `mods/winmotion-explorer-trail.wh.cpp`，全选并复制。
3. 在 Windhawk 主页点 **新建 Mod → 开始编写代码**。已安装过 WinMotion 的用户可以直接打开现有模组的源码编辑器。
4. 点右侧带行号的代码区，按 **Ctrl+A** 全选，再按 **Ctrl+V** 粘贴。确认顶部的 `@id` 是 `winmotion-explorer-trail`，`@version` 是 `0.3.2`，然后点 **编译 Mod** 并启用。

**第一次体验**　按 **Win+E** 打开文件夹，点窗口右上角的减号，再点任务栏里的文件夹图标。想看首次启动效果，可以完全退出一个桌面应用，再从桌面打开它。

**调整手感**　在 **WinMotion Explorer Trail → 设置** 中可分别调整最小化、还原和关闭时长，也可以关闭 **动态拖影**。应用无法提供窗口画面时，默认用主题色轮廓过渡。若其他模组也接管窗口最小化和还原，请先停用，以便观察 WinMotion 的效果。在 Windhawk 主页关闭 WinMotion 即可恢复系统动效。

## 兼容情况

以下使用反馈来自 **Windows 11 25H2（26200.9711）**。同一个应用的首次启动、最小化、还原和关闭可能有不同表现。

| 应用 | 已知表现 |
| --- | --- |
| 文件资源管理器 | 已观察到窗口过渡，适合用来试用最小化和还原。 |
| 抖音桌面版 | 测试机上首次打开有动效，点减号或从任务栏还原时仍看不到预期的过渡。0.3.3 兼容测试版也复现了这一现象。 |
| Steam | 0.3.2 已在模组配置中排除 Steam 和 Steam WebHelper。 |
| 其他桌面应用 | 模组按主窗口特征匹配。各应用的四种动作仍需分别验证。 |

[反馈兼容问题](https://github.com/Quasssarrrrrrrr/WinMotion/issues)时，请写明 Windows 版本、应用名称、触发动作，以及看到的效果。如果开启了模组日志，可以附上这次操作附近含 `first frame` 或 `WinMotion end` 的几行。

## 项目来源

窗口事件、快照和生命周期处理改编自 Abdullah Masood 的 **MacOS Minimize Animation 3.2.2**。上游还注明了 Potassiumuncher、MrCrustyToast 与 ReDrag 的贡献。WinMotion 在此基础上实现了等比缩放、按时间采样的拖影和中途反向过渡。

[上游源码](https://github.com/ramensoftware/windhawk-mods/blob/main/mods/macos-minimize-animation.wh.cpp)　·　[MIT 许可证](LICENSE)
