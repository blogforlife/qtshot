# QtShot 内部契约 v1（Windows 首版）

本目录由 lead 维护，并行开发期间冻结。四个模块通过这里定义的边界协作，不直接修改别人的文件。

## 模块目标与所有权

| Agent | 目录 | CMake target | 关键入口 |
| --- | --- | --- | --- |
| A Platform | `src/platform/win`、`src/core` | `qtshot_platform` | `WinScreenService`、`WinWindowEnumerator`、`ClipboardService`、`GlobalHotkeyService`、`AutoStartService` |
| B Overlay | `src/overlay/`、`src/ui/common/` | `qtshot_overlay` | 实现 `contracts/Overlay.h::ScreenshotSessionController` |
| C Canvas | `src/annotation/`、`src/compositing/`、`src/output/`、`src/ui/annotation/` | `qtshot_canvas` | 实现 `contracts/Canvas.h` 内的 3 个类 |
| D Pin & Settings | `src/pin/`、`src/settings/`、`src/ui/settings/`、`src/ui/pin/` | `qtshot_pin` | `SettingsStore`、`PinManager`（实现 `IPinService`）、`SettingsDialog` |
| Lead 集成 | `src/app/`、根 CMake、本目录、`scripts/` | `QtShot` executable | `AppController`、托盘、单实例、接线 |

依赖方向：所有模块 → `qtshot_platform`（仅 A 库）；B → C 的 `OutputController` / `IPinService` 接口；D → C 的 `ImageOutputService`；C 只通过 `IClipboardService` 调 A。A/B/C/D 的测试链接各自库，不链接 `QtShot` 可执行文件。

## 必须遵守的集成口径

- 坐标：`MonitorInfo::logicalGeometry`/`WindowCandidate::logicalGeometry` 是全局 Qt 逻辑坐标；`FrozenFrame::pixels` 是目标屏原始物理像素；`SelectionSnapshot::logicalRect` 是 overlay 内逻辑坐标，`basePixels` 是精确物理裁剪，`logicalSize` 为标注逻辑画布尺寸，`scaleX/scaleY` 为逻辑到物理倍率。不得用 `QWidget::grab` 代替采集或合成。
- 公共常量与路径在 `contracts/AppPaths.h`：`AppInfo::productName()` 返回工作名 `QtShot`，版本来自 `QTSHOT_VERSION`；`AppPaths::configDir()`/`dataDir()` 支持 `QTSHOT_CONFIG_DIR`/`QTSHOT_DATA_DIR` 环境覆盖（测试使用），默认目录为 GenericConfig/GenericData 下的 `QtShot`；`pinsDir()`、`logsDir()`、`defaultQuickSaveDir()` 随同提供。不要另写一套路径规则。
- C 的 `AnnotationController` 自己创建 `canvasWidget()` 与 `toolbarWidget()`（parent 为 nullptr 或内部 QObject 管理均可），B 负责 `setParent(overlay)`、定位、显隐、raise 与焦点。`canvasWidget()` 透明、只接收标注区域输入；`toolbarWidget()` 是普通子控件。`setSnapshot()` 清空并重建本次标注文档；`renderComposite()` 输出物理尺寸 QImage。
- B 收到工具栏 `actionRequested` 后完成复制/保存/快存/贴图；Undo/Redo 由 C 内部处理也可直接调用 controller 槽。输出只调用 `OutputController` 与 `IPinService::createPin`；成功才结束、失败保留会话。
- B 是整个会话（Idle/Selecting/Annotating/Outputting）的唯一状态机拥有者；进入会话暂停全局快捷键，结束/失败/取消恢复。文本编辑期间快捷键归 C，Esc 先 `handleEscape()`，返回 false 才取消会话。
- D 提供 `settingsChanged()` 信号；lead 在启动和设置变更时调用 A 的 `setHotkeys`（事务）、`setEnabled` 自启、同步 C 的 `ImageOutputService` 目录/格式与 B 的 `setMagnifierEnabled/setStyleDefaults`。D 的 `SettingsStore` 自身负责 JSON 持久化和非法值保护，须提供 `AppSettings settings() const`、`bool updateSettings(const AppSettings&, QString*)`、`bool resetSettings(QString*)`、`void requestClearHistory()`（或在设置对话框信号中发出）与信号 `settingsChanged()`、`historyClearRequested()`。
- C 的输出：`OutputController` 的 `message` 在成功时为可展示的结果（如“已复制”“已保存：文件名”），失败时为中文原因与下一步；手动保存对话框取消返回 false 且 `message` 为空，不视为失败。`ImageOutputService::saveImageAs` 取消时同样不报错。默认文件名格式 `QtShot_yyyy-MM-dd_HH-mm-ss`；默认快速保存格式 PNG，可切换 JPEG。
- D 的 `PinManager` 建议构造：`PinManager(IScreenService*, IClipboardService*, ImageOutputService*, SettingsStore*, QObject* parent=nullptr)`，继承 `QObject, IPinService`，额外提供 `signals: activeCountChanged(int), historyCountChanged(int)`。它可自动/在 `restoreAtStartup()` 加载历史；lead 在启动时调用 `restoreAtStartup()`。
- `AnnotationController`、`OutputController`、`ScreenshotSessionController`、`ImageOutputService` 的 Q_OBJECT 元对象分别由 C/B 的库把 `Canvas.h`/`Overlay.h` 列入该 target 源码并编译 moc；不要在 executable 或其它库重复列出这些契约头。
- 本轮只做 Windows 10/11 x64 与 Qt 6.8.3 MSVC2022 64-bit；不链接 QtNetwork/Quick/WebEngine。不要引入外部运行时依赖。所有用户可见文案用简体中文；测试日志不记录真实屏幕像素内容。

## 构建

仓库：`D:\MyData\pixpin-prd\qtshot`。工具链：Qt `D:\MyData\toolchains\Qt\6.8.3\msvc2022_64`；VS2022 Community `C:\Program Files\Microsoft Visual Studio\2022\Community`（CMake/Ninja 在 `Common7\IDE\CommonExtensions\Microsoft\CMake` 下）。调用 `scripts\build.cmd` 配置并构建 Release；`scripts\test.cmd` 运行 CTest。构建目录 `build/`，可执行/测试位于 `build/bin`。若在本机首次配置失败，先确认子目录 `CMakeLists.txt` 已由 owner 添加并被根 CMake 引用。
