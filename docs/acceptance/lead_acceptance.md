# QtShot 基础版交付验收记录（lead）

> 日期：2026-12-30。范围：按 `D:\MyData\pixpin-prd\PixPin_Basic_PRD_V1.0.md` 与
> `D:\MyData\pixpin-prd\implementation\QtShot_Qt_4Agent_实施计划.md` 实现的 Windows 基础版。
> 结论：**开发构建、自动化测试与自包含部署包已完成；受工作站锁屏限制，真实鼠标/键盘下的
> 截图主链路人工验收未完成**。本记录只把实际运行并留有证据的项目列为已验证。

## 1. 交付物

- 源码与构建脚本：`D:\MyData\pixpin-prd\qtshot\`
- 自包含 Windows 运行包：`D:\MyData\pixpin-prd\qtshot\dist\QtShot\QtShot.exe`（整个 `dist\QtShot\` 目录复制即用）
- 免安装压缩包：`D:\MyData\pixpin-prd\qtshot\QtShot_portable_0.1.0_win64.zip`（与 `dist\QtShot-portable-0.1.0-win64.zip` 同一文件；解压后运行 `QtShot\QtShot.exe`；SHA-256 `E6BB2242B40674FAE38682F3D44D986F914824F9735D88D3D6FD710D90E062BC`）
- 使用、构建、部署与默认快捷键：`D:\MyData\pixpin-prd\qtshot\README.md`
- 测试证据：`D:\MyData\pixpin-prd\qtshot\e2e\logs\`；真实窗口截图：`D:\MyData\pixpin-prd\qtshot\e2e\*.png`

## 2. 构建与工具链

- Qt 6.8.3 MSVC 2022 x64（安装于 `D:\MyData\toolchains\Qt\6.8.3\msvc2022_64`）+ Visual Studio 2022 Community + CMake + Ninja；C++20，Release。
- `scripts\build.cmd` 切入 UTF-8 代码页（`chcp 65001`）。这是必需的：默认 CP936 下 Ninja 读取到乱码的
  `msvc_deps_prefix`，不会记录头文件依赖；旧 build 目录可能因此混用不同头文件版本编译出的 `.obj`。
  修复后在**全新** `build` 目录配置，`ninja -t deps` 已确认目标文件带有头文件依赖（例：
  `AnnotationController.cpp.obj` 195 项、`OverlayWindow.cpp.obj` 217 项）。
- 本机 MSVC 14.44 的 `__msvc_string_view.hpp` 有 5 处 `<= >` 损坏 token；根 `CMakeLists.txt` 检测到该
  缺陷时只在构建目录生成修复副本并前置 include，不改系统头文件；健康工具链不会启用该兼容逻辑。
- 以全新 `build` 目录执行 `scripts\build.cmd` 成功，产出 `QtShot.exe`、`qtshot_tests_d.exe` 及各测试目标。

## 3. 自动化测试

在全新 `build` 目录执行 `scripts\test.cmd --output-on-failure` 的结果见下表；全部为 Qt Test / CTest 自动化用例。

| CTest 名称 | 结果 | 说明 |
| --- | --- | --- |
| `tst_hotkeys` | Passed | A：热键映射 42 项通过（20 + 13 + 9） |
| `tst_mapping` | Passed | A：窗口/坐标映射 37 项通过（19 + 6 + 5 + 7） |
| `tst_winservices` | Passed | A：27 项通过，0 failed / 0 skipped |
| `tst_noapp` | Passed | A：无 Qt 应用场景退出码 0 |
| `b_overlay` | Passed | B：19 passed, 0 failed, 0 skipped, 0 blacklisted（离屏） |
| `d_pin_settings` | Passed | D：28 passed, 0 failed, 0 skipped（离屏） |
| `tst_canvas` | Passed | C：45 passed / 0 failed（标注、遮挡、合成、编码、输出与控制器；含手动保存目录选择与界面回退两条新用例） |

覆盖重点：热键与窗口映射、屏幕采集/剪贴板/开机启动服务、截图会话与选区几何、Overlay 鼠标/键盘/工具栏、
标注（形状、文字、序号、遮挡隐私规则、撤销/重做、Z 序）、PNG/JPEG 编码与输出、贴图生命周期与 SQLite
持久化、设置存储/校验/恢复默认。

收尾时接入 C 的完整测试目标并修复手动保存目录记忆联动后，重新构建（exit 0）并执行全量 CTest：
7/7 Passed；随后 `--repeat until-fail:3` 连续 3 轮 7/7 通过。证据：
`e2e\logs\lead-save-dir-fix-build.log`、`lead-save-dir-fix-tests.log`、`lead-save-dir-fix-tests-repeat.log`。
C 在交付说明中提到已对自身用例连续运行 12 次；本轮根构建的验证以上述日志为准。

## 4. 真实程序启动验证（部分，受锁屏限制）

测试环境在实现期间处于 Windows 锁屏状态（前台为 `LockApp`）。不能发送真实桌面级鼠标/键盘输入，因此
改用 Win32 `PrintWindow` 抓取 Qt 窗口真实渲染结果，并向目标 HWND `PostMessage` 鼠标消息完成窗口内点击。
这些证据不是像素级自动化测试，也不能替代下列“未验收”项。

已验证：

- 用隔离的 `QTSHOT_CONFIG_DIR` / `QTSHOT_DATA_DIR` 启动开发构建 `QtShot.exe`，首次引导（640×470）正常出现。
- 通过窗口消息点击「下一步」→「下一步」→「开始使用」，引导关闭；`settings.json` 写入 `onboarded: true`，
  默认全局热键为 `Ctrl+1`（截图）、`Ctrl+2`（贴出剪贴板图片）、`Ctrl+3`（恢复最近关闭的贴图），
  `data\pins.db` 被创建。
- 再次启动同一隔离环境的第二实例：第二个进程退出，第一实例前置并打开「QtShot 设置」窗口；设置窗口
  正常渲染，七分区与三项快捷键内容可见（当前截图停在「快捷键」页）。
- 证据：`e2e\onboarding-step2.png`、`e2e\onboarding-step3.png`、`e2e\settings-general.png`、`e2e\config\settings.json`、`e2e\data\pins.db`。
- 开发构建在启动验证时未崩溃；随后已关闭该测试进程。

**未验收（不得视为通过）**：

- 真实鼠标拖拽框选、窗口悬停选择、`Tab` 窗口候选、放大镜、选区/标注编辑的真实桌面操作。
- 真实全局热键触发、真实剪贴板读图/写图、真实屏幕输出的视觉与文件落盘（仅离屏与逻辑层已被自动化覆盖）。
- 真实贴图创建/拖动/缩放/旋转/翻转/关闭/销毁/历史恢复，以及重启时的贴图恢复与开机启动。
- 真实多屏/混合 DPI、中文 IME、文件对话框、托盘菜单和系统通知交互。
- 锁屏状态下的窗口消息测试不覆盖安全桌面（UAC/锁屏）上的行为；也不代表通用人工可用性验收。

## 5. 部署包

- `scripts\deploy.cmd` 从构建产物生成 `dist\QtShot\`，内置 Qt 运行时、平台/图像/SQLite 插件及 MSVC CRT，
  复制整个目录即可在无 Qt 开发环境的 Windows x64 上运行。
- 已通过 `dumpbin` 检查：`QtShot.exe` 与部署的 Qt DLL、`qsqlite.dll` 不导入 QtNetwork/Quick/QML/WebEngine；
  部署脚本会删除 windeployqt 额外带入的 `Qt6Network.dll`、`tls\`、`networkinformation\` 与多余 SQL 驱动。
- 最终部署与打包后启动冒烟结果见本文件末尾「收尾更新」。

## 6. 已知环境残留与注意事项

1. Agent B 在定位一次回归时对 `tst_b_overlay.exe` 开启了 PageHeap，残留注册表键：
   `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\tst_b_overlay.exe`
   （`GlobalFlag=0x02000000`、`PageHeapFlags=0x3`）。当前会话非管理员无法删除。启用后测试仍通过，但用时与
   堆行为会变化。建议管理员执行：
   `"C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\gflags.exe" /i tst_b_overlay.exe -hpa`，或删除该键。
2. `build-a`、`build-b`、`build-c`、`build-d` 等旧 Agent 目录可能早于 UTF-8 修复；后续若复用须删除后重新配置。
   根 `build` 已按修复后的脚本重建。
3. 根 `CMakeLists.txt` 的 STL 兼容副本只作用于构建出的目标，不影响系统安装，也不修复其他程序的 MSVC 问题。

## 7. 复现

```powershell
cd D:\MyData\pixpin-prd\qtshot
.\scripts\build.cmd
.\scripts\test.cmd --output-on-failure
.\scripts\deploy.cmd
.\dist\QtShot\QtShot.exe
```

使用隔离配置启动（不触碰真实用户数据）：

```powershell
$env:QTSHOT_CONFIG_DIR='D:\MyData\pixpin-prd\qtshot\e2e\config'
$env:QTSHOT_DATA_DIR='D:\MyData\pixpin-prd\qtshot\e2e\data'
.\dist\QtShot\QtShot.exe
```

## 8. 收尾更新

- **C 目标接入。** `tests/c_canvas` 已接入根构建并随 `scripts\build.cmd` 编译通过；根构建现登记
  7 个 CTest：`tst_hotkeys`、`tst_mapping`、`tst_winservices`、`tst_noapp`、`tst_canvas`、
  `b_overlay`、`d_pin_settings`。修复后的连续 3 轮结果均为 100% tests passed。
- **手动保存目录记忆联动（收尾修复）。** 基础 PRD 的 B-SET-02 / B-OUT-02 要求：手动保存默认进入系统图片
  目录，开启“记住上次手动保存目录”时才使用并保留上次手动保存目录，快速保存不得改变该记忆。
  收尾修复了此前 `AppController` 在关闭记忆时误用快速保存目录、`PinManager::applySettings` 覆盖服务目录、
  手动保存目录未写回设置以及关闭记忆后同一会话仍沿用旧目录的问题：
  `AppPaths::defaultManualSaveDir()` 返回系统图片目录（不可用时回退用户主目录）；`AppController` 在手动保存
  成功后只在开启记忆时持久化 `lastSaveDir`，关闭时把服务目录复位为图片目录；`ImageOutputService` 未设置
  可用手动目录时回退到图片目录而不是快速保存目录；`PinManager` 不再覆盖该目录。此联动属于收尾代码修复，
  未新增专门自动化用例（现有 7/7 继续通过）；原生保存对话框中的真实点选仍需在解锁后的桌面人工验收。
- **手动保存默认目录回退（用户反馈后的最终修复）。** 用户在实际运行时反馈：手动保存弹出 Windows
  保存框、点确定后失败。复现与探针验证表明，这台受管电脑按**可执行文件所在路径**施加写入限制：
  同一 `QtShot.exe` 从 `D:\MyData\...\dist\QtShot\` 运行时会写 `Pictures`、`Desktop`、`Documents`
  被拒绝（Win32 `CreateFileW` 返回 `ERROR_ACCESS_DENIED`，PowerShell 写同一目录却成功，说明不是普通
  ACL，也不是 Qt/OneDrive 故障）；把同一 exe 复制到 `%TEMP%` 或 `D:\` 下运行则可写。Windows 自己的
  原生保存框被拒绝后弹出“无权在此位置保存，是否保存到图片文件夹？”，选择是/否后保存框关闭且无落盘，
  Qt 将空路径按取消处理，所以界面看似确定后没有保存成功，也没有错误提示。修复为**运行时目录可写性探测**：
  `AppPaths::directoryAcceptsWrites()` 用临时探针判断目录；`SettingsStore` 在旧默认 `桌面\QtShot`
  不可写时把快速保存默认目录改为 `<dataDir>\screenshots`；手动保存（`saveImageAs`）每次按
  可写 lastSaveDir → Pictures → 已存在且可写的自定义 quickSaveDir →`<dataDir>\screenshots` →
  `%TEMP%\QtShot` 选择起点。回退时成功提示追加“默认图片目录不可写，已自动改用可写目录”并显示实际路径，
  不创建用户自定义 quickSaveDir；快速保存不静默换目录，自定义目录不可写时明确报错。C 的
  `tests\c_canvas\tst_canvas.cpp` 新增 `saveDirectorySelectionLogic`（6 种分支）与
  `saveImageAsOffscreenFallback`（offscreen 驱动器执行完整 OutputController 保存链路）两项用例。
  root 重新构建成功，`scripts\test.cmd -V`：**7/7 CTest 通过**，198 个 Qt PASS、0 failed；
  `tst_canvas` 45 passed，其余 A/B/D 计数见第 3 节。最终证据：`docs\acceptance\final-tests.log`。
  **限制：** 18:55 起工作站锁屏，无法再用真实鼠标/键盘重复原生保存框回归；目录探针、offscreen
  对话框、文件落盘与文案已由自动化覆盖。解锁后建议用户按默认流程再点一次保存确认。
- **上一轮（手动保存默认目录回退修复前）部署与打包后启动冒烟。** 使用修复后的根 `build` 重新执行 `scripts\deploy.cmd`（exit 0），
  `dist\QtShot\` 重新生成，共 22 个文件（含 windeployqt 生成的 `使用说明.txt`）、约 27.6 MB；脚本确认平台/图像/SQLite 插件存在且不含
  QtNetwork/Quick/WebEngine 等未使用模块。随后用隔离的 `QTSHOT_CONFIG_DIR=e2e\smoke-final-config`、
  `QTSHOT_DATA_DIR=e2e\smoke-final-data` 启动打包后的 `dist\QtShot\QtShot.exe`：进程保持运行 4 秒未退出、
  `pins.db` 创建、标准错误为空，随后已停止；首次引导因锁屏未完成，因此该配置目录此次未写入 final
  `settings.json`。证据：`e2e\logs\lead-final-deploy.log`、`lead-packaged-stdout.log`、
  `lead-packaged-stderr.log`。
- **便携 ZIP 复核。** 初版用 PowerShell `Compress-Archive` 生成的 ZIP 条目使用反斜杠分隔符，虽然
  Windows 资源管理器可解压，但对其他解压工具不够规范，已替换为 C 用 `System.IO.Compression` 重新打包并校验的版本：
  22 个条目全部为正斜杠、顶层唯一 `QtShot/`、中文文件名可按 UTF-8 读取、不含禁用 Qt 模块；包内
  `QtShot.exe` 的 SHA-256 与当前 `build\bin\QtShot.exe` / `dist\QtShot\QtShot.exe` 一致
  （`BCD6A1B823AF31F916F6C28B227B4919A5C78835D60EACB2675CAA79435A4AE4`）。C 另已实测：将 ZIP 解压到全新目录、
  从 PATH 去掉 Qt 工具链并以隔离配置/数据目录启动，进程 6 秒后仍存活且响应正常，加载的 Qt/qwindows/qsqlite 模块均来自包内，
  标准输出与标准错误为空，数据目录生成 SQLite 库文件，随后正常停止。该测试仍属启动/常驻冒烟，不替代真实 GUI 交互验收。
- **正式外发前待补。** 便携包未收录 LICENSE/NOTICE 等 Qt LGPLv3 第三方许可证文本，且没有代码签名；正式对外分发前需由发布负责人
  补齐许可证材料、履行 LGPLv3 义务（含可替换动态库的方式）并完成代码签名。`packaging\windows\` 下的
  Inno Setup 安装器与 `QtShot.iss` 仍是从属草稿，未实跑；实际便携部署入口是 `scripts\deploy.cmd`。
- **最终部署与打包（手动保存默认目录回退修复后）。** 使用修复后根 `build`（`QtShot.exe` SHA-256
  `7168B4AD79AAFE503C635AC55AD9C5E1072FB8BE44626DC12DF16C13339FE866`）重新运行
  `scripts\deploy.cmd` 成功；脚本新增把 `TEMP`/`TMP` 指向仓库内 `build\deploy-tmp` 的处理，避免受管
  机器拒绝 `windeployqt` 写用户临时目录（可用 `QTSHOT_DEPLOY_TMP` 覆盖）。最终 `dist\QtShot\` 有
  21 个文件，与当前构建 exe 哈希一致；重新生成的便携 ZIP 有 21 个条目、全部正斜杠分隔、唯一顶层为
  `QtShot/`，包内 exe 与 `build\bin\QtShot.exe` 哈希一致，ZIP 文件 12,722,902 字节，SHA-256
  `E6BB2242B40674FAE38682F3D44D986F914824F9735D88D3D6FD710D90E062BC`。最终 ZIP 由 lead 在
  19:15 复核；因锁屏未重复启动最终包做真实窗口冒烟，上一轮启动冒烟仅证明同一运行时布局可启动。
- **仍待人工验收。** 第 4 节列出的真实鼠标/键盘、真实屏幕输出与文件保存对话框、贴图交互、托盘/通知等
  项目仍受锁屏限制，不因自动化测试或窗口消息冒烟而视为已人工验收通过。PageHeap 注册表残留仍待管理员清理。
