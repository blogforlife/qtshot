# D（Pin & Quality）验收记录与未验收清单

> 状态：仅完成自动化单元测试（Qt offscreen 平台）与代码级自检。
> **没有任何一项经过真实桌面人工验收**；下列“未验收”项需由 lead/人工在真实 Windows 桌面执行并记录结果。
> 更新：2026-12-30

## 1. 已运行并有证据的自动化检查

| 项 | 命令 | 结果 |
|---|---|---|
| D 测试目标构建 | `$env:QTSHOT_BUILD_DIR='D:\MyData\pixpin-prd\qtshot\build-d'; & 'D:\MyData\pixpin-prd\qtshot\scripts\build.cmd' --target qtshot_tests_d` | 成功（`bin\qtshot_tests_d.exe` 链接通过） |
| D 测试可执行文件（offscreen） | `QT_QPA_PLATFORM=offscreen build-d\bin\qtshot_tests_d.exe` | **28 passed, 0 failed, 0 skipped**（约 2.4 s） |
| CTest 注册 | `scripts/test.cmd -R d_pin_settings`（`QTSHOT_BUILD_DIR=build-d`） | `1/1 Test #6: d_pin_settings ... Passed`，labels `d;unit` |

测试隔离：每个用例用 `QCoreApplication::applicationDirPath()/d_test_tmp/qtshot-XXXXXX` 作为临时目录，并设置 `QTSHOT_CONFIG_DIR` / `QTSHOT_DATA_DIR`；不触碰真实用户配置与数据。

### 已覆盖（离屏、逻辑层）

- SettingsStore：默认值；持久化与重载；非法值保留旧值；`historyLimit` 夹取 10–500；损坏 JSON 备份为 `settings.json.bak` 后默认值回退；不支持的新 schema 备份后回退；恢复默认不删历史/文件；`requestClearHistory()` 发 `historyClearRequested`；`quickSaveDir` 空值解析为 `AppPaths::defaultQuickSaveDir()` 且不创建目录；原子保存（QSaveFile）。
- PinRepo（SQLite）：打开与 CRUD；close→history（closed_at LIFO）、restore→active、重开持久化；历史上限夹取与超限淘汰（旧 PNG 同步删除）；destroy 删除记录与 PNG 且不复活；active 上限 50；未来 schema 拒绝且不破坏数据；无版本旧表迁移。
- PinManager：创建/关闭/恢复（Ctrl+3 语义）；锁定贴图拒绝单窗关闭/销毁；启动恢复开/关两种路径（关→上次 active 转 history，历史不自动打开）；历史上限与清空历史（保留 active）；剪贴板贴图创建（含 50 上限失败回滚）；损坏 PNG 跳过不阻塞其他；销毁确认流程（测试内驱动 `QMessageBox`）。
- PinWindow：滚轮缩放（10% 步进、10%–400%）、Ctrl+滚轮不透明度、旋转/翻转/重置的显示尺寸与属性；锁定拦截操作；输出使用原始 `StoredImage.pixels`（不应用显示变换）；位置夹取 `clampTopLeftToWorkAreas` 与 `ensureVisibleOnScreens`（离屏 primary screen 下从屏外拉回并持久化位置）。
- SettingsDialog（offscreen 冒烟）：对话框可见且尺寸不超过 1024×768；`sectionList` 与各主要控件存在；开机自启失败时后端已调用、store 不变、勾选回退，成功时落库；快捷键失败时 `setHotkeys` 已调用、store 不变、编辑框回退，成功时事务提交并落库；打开数据目录按钮发出 `openDataDirRequested`；重看引导按钮发出 `onboardingRequested`。**未**在测试中驱动恢复默认与清空历史的确认框流程。

## 2. 已实现但**未**在真实桌面验收

以下按 PRD 条目列出，状态均为“待人工/真实桌面验证”，不得视为通过：

- **B-PIN-01 贴图创建**：截图贴图出现在选区左上角（真实多屏/DPI 坐标）；剪贴板贴图在指针所在屏工作区居中、>80% 宽/高时等比适配显示、原图不变。
- **B-PIN-02 显示变换**：滚轮以指针下贴图生效（无需焦点）、10% 步进与 10%–400% 夹取、top-left 锚点；Ctrl+滚轮不透明度 5% 步进 10%–100%（仅图像层）；旋转 90° 顺/逆时针、水平/垂直翻转、重置；显示形状随变换变化；所有显示属性不写回原图。
- **B-PIN-03 置顶与锁定**：切换置顶动态设置 `WindowStaysOnTopHint` 后不重建、不丢位置/状态；任务栏可找回；锁定后禁止拖动/方向键/滚轮/旋转/翻转/重置/置顶/关闭/销毁，仍可复制/保存/快存/右键/解锁；锁定标识为自绘叠加、不进入输出；被拒绝操作给轻提示、不弹模态。
- **B-PIN-04 键盘与移动**：仅当前焦点贴图响应 L、T、Esc、Ctrl+D、方向键（1 px / Shift 10 px）；Ctrl+D 确认框默认取消、对话框打开时 Esc/Ctrl+D 归对话框；跨屏移动及拖动/缩放后保持 ≥48×48 可见区；关闭/销毁语义（先提交再隐藏；锁定不允许单窗关闭；销毁删除记录与 PNG）。
- **B-PIN-05 右键菜单与输出**：右键不移动；菜单项完整且不可用/锁定项置灰；复制/保存为/快速保存调用 `ImageOutputService` 输出原始存储图像、不带窗口/边框/锁定标识；成功贴图保持打开、不进历史；失败提示但保留；保存对话框打开时 Esc 不关闭贴图；真实剪贴板与文件保存/另存/快速保存目录行为。
- **B-PIN-06 关闭/销毁/恢复**：真实 `QMessageBox` 交互（默认取消、Esc 取消）；销毁后 Ctrl+3 不可复活；提交失败保持窗口显示并提示；DB 与 PNG 文件真实读写失败场景。
- **B-PIN-07 持久化与恢复**：真实进程退出/重启后 `restoreOnStartup` 两种路径；崩溃后最近成功状态可恢复（拖动/变换有防抖保存，释放时立即保存）；历史 LIFO；超限淘汰；损坏单条跳过；`prepareForShutdown()` 由 lead 正常退出前调用的实际时序。
- **B-SET-01 设置对话框**：七个分区（通用/截图/标注/贴图/保存/快捷键/关于与数据）的布局、1024×768 可显示、键盘焦点与 Tab 顺序、中文标签可读性、单实例前置、非模态、关闭不退出应用、重复打开前置。
- **B-SET-02**：标注默认样式等标注分区控件在真实 UI 的可操作性与持久化。
- **B-SET-03**：三项快捷键录制（接受 Qt 键序列）、使用 A 的 `setHotkeys` 事务验证、失败不保存并显示错误、重复键检测；与 A/热键后端联调后的实际注册/注销。
- **B-SET-04**：恢复默认设置（确认框、仅恢复设置默认，不动历史/另存文件）的真实 UI 流程。
- **B-SET-05**：保存分区（快速保存目录选择/显示、PNG/JPEG 默认格式、记住上次手动保存目录）与真实文件输出联动。
- **B-SET-06**：清空历史确认（默认取消）→ 信号 → lead 接 `PinManager::clearHistory` 的真实端到端；历史数量控件 10–500 的下调确认与即时生效。
- **B-ONB-05**：重看引导按钮发 `onboardingRequested()` 信号，由 lead 实际接入引导界面（D 未实现引导页面本身）。
- **关于与数据**：版本/构建/平台来自 `AppInfo` 的真实显示；打开数据目录的真实资源管理器行为。
- **开机自启**：真实注册表 Run 项写入/删除/回滚（`IAutoStartService` 实际实现由 A/lead 提供，D 只用接口）。
- **真实剪贴板**：`IClipboardService` 实际实现的读图/写图、透明通道保留、非位图/损坏/空图返回错误且不弹截图层、不改剪贴板内容。
- **真实多屏/DPI**：混合 DPI 缩放、屏幕拔插/分辨率变化后的夹取、`QScreen::geometryChanged` 连接效果、跨屏移动与 48×48 可见区。
- **托盘/应用退出**：`prepareForShutdown()` 与托盘退出流程的真实联动；PinManager 析构只关窗口不丢 DB；正常退出不丢未关闭贴图。
- **长稳/性能**：长时间运行、大量贴图/历史记录、内存与句柄、PNG 落盘/淘汰的性能。

## 3. 已知限制/说明

- `PinManager::historyCountChanged` 仅在数量变化时发出（达到历史上限后关闭一条同时淘汰一条，数量不变则不重复发信号）；测试按此预期。
- `PinWindow::ensureVisibleOnScreens()` 仅在位置被夹取（发生移动）时返回 `true`；已可见时返回 `false`。
- 测试中的 `SettingsDialog` 仅做控件/信号冒烟，未做像素级截图对比或真实交互验证。
- 离屏平台不支持 `raise()` 等窗口管理操作，测试输出中的相关 QWARN 属平台限制。
- 以上自动化测试通过不代表任何 GUI 人工验收已通过。

## 4. 复现命令

```powershell
$env:QTSHOT_BUILD_DIR='D:\MyData\pixpin-prd\qtshot\build-d'
& 'D:\MyData\pixpin-prd\qtshot\scripts\build.cmd' --target qtshot_tests_d
& 'D:\MyData\pixpin-prd\qtshot\scripts\test.cmd' -R d_pin_settings --output-on-failure
# 或直接运行（Qt bin 在 PATH 中，QT_QPA_PLATFORM=offscreen）
& 'D:\MyData\pixpin-prd\qtshot\build-d\bin\qtshot_tests_d.exe'
```
