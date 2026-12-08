# WinMotion

WinMotion 是一个 Windows 11 的 Windhawk 模组。窗口最小化时等比缩向任务栏，再点图标时从任务栏展开。移动中的窗口会留下短暂的柔和拖影。动画进行到一半时再次点击，可以从当前位置反向。

当前版本为 **0.3.2**。模组在 Windhawk 中显示为 **WinMotion Explorer Trail**。

## 安装或更新

1. 安装并打开 [Windhawk](https://windhawk.net/)。
2. 打开本仓库的[模组源码](mods/winmotion-explorer-trail.wh.cpp)，点击 GitHub 文件页上的 **Copy raw file** 复制完整内容。也可以在仓库首页点 **Code → Download ZIP**，解压后用记事本打开 `mods/winmotion-explorer-trail.wh.cpp`，全选并复制。
3. 首次安装时，在 Windhawk 主页右下角点 **新建 Mod → 开始编写代码**。更新时直接打开已安装的 WinMotion 源码编辑器。
4. 点击右侧带行号的代码区，按 **Ctrl+A → Ctrl+V**。确认顶部的 `@id` 为 `winmotion-explorer-trail`、`@version` 为 `0.3.2`，再点 **编译 Mod** 并启用。
5. 在 Windows 的 **设置 → 辅助功能 → 视觉效果** 中打开 **动画效果**。如果另一个模组也接管窗口最小化和还原，先停用它，再体验 WinMotion。

打开一个文件夹，点右上角减号，再点任务栏里的文件夹图标。要体验首次启动，可完全退出一个桌面应用，再从桌面图标打开。需要恢复系统动效时，在 Windhawk 主页关闭 WinMotion。

## 动效与设置

| 动作 | 0.3.2 的表现 |
| --- | --- |
| 首次打开 | 能在主窗口显示前接手时，从同屏鼠标所在位置附近展开。若窗口已经出现，则沿用首次显示，避免补播第二次。文件资源管理器的新窗口展开需要单独开启。 |
| 最小化 | 默认用 275 毫秒等比收起。任务栏图标位置未知时，使用估算位置。 |
| 从任务栏还原 | 默认用 350 毫秒展开。已显示的窗口切换到前台时，无需再播一次还原动画。 |
| 关闭窗口 | 默认用 225 毫秒收起，窗口内容先淡出。遇到点击 × 会隐藏到托盘的软件，可以单独开启实验性的托盘收起效果。 |

在模组的 **设置** 页可以调整三种时长或关闭 **动态拖影**。应用无法提供窗口画面时，默认使用主题色轮廓过渡。

## 兼容情况

以下为 Windows 11 25H2（26200.9711）上的使用反馈。四个动作取决于应用如何创建、显示、最小化和关闭主窗口。

| 应用或场景 | 已知情况 |
| --- | --- |
| 文件资源管理器 | 已观察到窗口过渡，可用于首次试用。 |
| 抖音桌面版 | 首次打开有动效。点减号收起、点任务栏还原时，测试机上看不到预期过渡。后续 0.3.3 兼容实验在同一台电脑上仍复现此问题。 |
| Steam 客户端 | 0.3.2 的模组配置排除了 Steam 和 Steam WebHelper。 |
| 其他桌面应用 | 根据主窗口特征匹配。各应用的四种动作仍需分别验证。 |

反馈时请写明 Windows 版本、应用名称、触发动作和实际表现。若方便，开启模组日志并复现一次，附上该动作附近带 `first frame` 或 `WinMotion end` 的几行即可。

## 来源与许可

窗口事件、快照和生命周期处理改编自 Abdullah Masood 的 **MacOS Minimize Animation 3.2.2**。上游还注明了 Potassiumuncher、MrCrustyToast 与 ReDrag 的贡献。WinMotion 在此基础上实现了等比缩放、按时间采样的拖影以及中途反向过渡。[上游源码](https://github.com/ramensoftware/windhawk-mods/blob/main/mods/macos-minimize-animation.wh.cpp) · [MIT 许可证](LICENSE)
