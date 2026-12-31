# QtShot Windows 打包与部署（草案）

> **收尾更新（lead，2026-12-30）：** 本目录是 Agent A 提供的安装器/部署草案，`QtShot.iss` 与
> `packaging\windows\deploy.cmd` 未实际执行，安装器未编译；本文末尾“未实际运行”等说明只针对这两份草稿。
> 实际便携部署使用仓库 `scripts\deploy.cmd`，已成功生成并验证 `dist\QtShot\`；免安装包为
> `dist\QtShot-portable-0.1.0-win64.zip`（仓库根目录同名内容文件 `QtShot_portable_0.1.0_win64.zip`，
> SHA-256 `E6BB2242B40674FAE38682F3D44D986F914824F9735D88D3D6FD710D90E062BC`）。便携包未含第三方
> 许可证文本、未签名，正式外发前需补齐。详见 `docs\acceptance\lead_acceptance.md` 第 8 节。

> 状态：**草稿，尚未在干净虚拟机/正式安装包上端到端执行**。本文档与同目录的
> `deploy.cmd`、`QtShot.iss` 是 Agent A（Platform）按实施计划 A-07 提供的部署
> 说明和脚本草稿；正式发布前必须由发布负责人在无 Qt 的 Windows 10/11 x64 环境
> 上按第 8 节逐项验证，并由负责人补齐许可证、NOTICE、图标和代码签名证书。

## 1. 目标

- 使用 Qt 6.8.3 MSVC 2022 x64 动态库 + `windeployqt` 生成最小运行时。
- 运行时只包含 Qt Core / Gui / Widgets / Sql 及 SQLite 驱动；**不得出现
  `Qt6Network.dll`**，也不包含 Quick / Qml / WebEngine 等未使用模块。
- 用 Inno Setup 生成 x64 安装包，支持覆盖升级；卸载时默认保留用户数据，
  经用户确认后才删除。
- 应用版本（关于页）、安装包版本、构建版本三者一致：版本号来自根
  `CMakeLists.txt` 的 `project(QtShot VERSION 0.1.0 ...)`，并通过
  `QTSHOT_VERSION` 编译定义传入应用（当前 `0.1.0`）。

非目标（本目录不负责）：便携版、商店版、自动更新、代码签名证书申请、托盘菜单 /
设置界面实现。

## 2. 前置条件

| 项目 | 要求 |
| --- | --- |
| 构建环境 | VS 2022 Community x64 工具链 + CMake + Ninja + Qt 6.8.3 MSVC2022 x64 |
| Qt 路径 | 默认 `D:\MyData\toolchains\Qt\6.8.3\msvc2022_64`（可用环境变量 `QTDIR` 覆盖） |
| 应用可执行文件 | 先构建目标 `qtshot_app`，产物 `bin\QtShot.exe`（target 名 `qtshot_app`，`OUTPUT_NAME "QtShot"`） |
| 安装器 | Inno Setup 6.3+（`ISCC.exe`；使用 `x64compatible` 架构标识需要较新版本） |
| 可选 | `signtool.exe`（Windows SDK）与负责人提供的代码签名证书 |
| 发布物料 | `LICENSE`、`NOTICE`、第三方许可证文本（由发布负责人提供，本目录不生成） |

## 3. 构建 → 部署 → 安装包流程

```bat
rem 在仓库根目录执行（cmd）
set QTSHOT_BUILD_DIR=D:\MyData\pixpin-prd\qtshot\build-a
call scripts\build.cmd --target qtshot_app

rem 生成最小运行时到全新的空目录（脚本拒绝覆盖非空目录）
call packaging\windows\deploy.cmd build-a\bin\QtShot.exe dist\QtShot

rem 按第 6 节验证 dist\QtShot，再拷入 LICENSE / NOTICE / 第三方许可证文本

rem 编译安装包（QtShot.iss 为草稿，GUID 与文案需负责人确认）
iscc /DStageDir=dist\QtShot /DMyAppVersion=0.1.0 packaging\windows\QtShot.iss

rem 正式发布前签名（证书与时间戳服务由负责人提供）
signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 dist\installer\QtShot-0.1.0-x64-setup.exe
```

说明：`deploy.cmd` 假设 `QtShot.exe` 是完整应用构建的产物；本仓库当前由其他
Agent 并行实现 `qtshot_app`，打包负责人需等整库（含 `qtshot_app`）构建成功后再
执行。Qt 自带的 `windeployqt.exe` 在本次实现环境里查询 `qtpaths` 时报
`Error creating stdout temporary file`，**Agent A 未能实际运行部署脚本**；
这是环境限制，不是脚本已验证通过的证据。

## 4. 运行时文件清单（`deploy.cmd` 产物）

核心文件（`QtShot.exe` 直接或间接依赖）：

| 路径 | 说明 |
| --- | --- |
| `QtShot.exe` | 应用主程序（来自 `build-a\bin\QtShot.exe`） |
| `Qt6Core.dll` | Qt 核心 |
| `Qt6Gui.dll` | Qt GUI |
| `Qt6Widgets.dll` | Qt Widgets |
| `Qt6Sql.dll` | Qt SQL（贴图库 `QSQLITE`） |
| `platforms\qwindows.dll` | Windows 平台插件（必需） |
| `styles\qmodernwindowsstyle.dll` | Qt 6.8 风格插件（windeployqt 按需部署） |
| `imageformats\*.dll` | windeployqt 按可用列表部署的图片格式插件（PNG 内置于 QtGui；jpeg/gif/ico/svg 等按构建可用性） |
| `sqldrivers\qsqlite.dll` | **必需**，SQLite 驱动（`QSQLITE`） |
| `vcruntime140.dll`、`vcruntime140_1.dll`、`msvcp140.dll` | MSVC x64 运行库（若 `windeployqt --compiler-runtime` 已部署；否则由安装器附带或声明系统需安装 VC++ 2015–2022 x64 Redistributable） |
| `licenses\` 等 | 由发布负责人补充的许可证与 NOTICE（草稿缺失，见第 9 节） |

明确禁止 / 应清理：

- `Qt6Network.dll`（计划要求不得携带；Qt6Sql 的 SQLite 驱动不需要网络模块）。
- `Qt6Quick.dll`、`Qt6Qml.dll`、`Qt6QuickWidgets.dll`、`Qt6WebChannel.dll`、
  `Qt6WebEngine*.dll`、`Qt6Multimedia.dll`、`Qt6Pdf.dll`（未链接的模块）。
- `sqldrivers\qsqlodbc.dll`、`qsqlpsql.dll`、`qsqlmimer.dll`、`qsqloci.dll`、
  `qsqldb2.dll`（用不到且可能引入额外依赖；只保留 `qsqlite.dll`）。
- `qsqlpsql.dll` / `qsqlodbc.dll` 等被 `windeployqt` 一起复制时，`deploy.cmd`
  会自动删除；`qsqlite.dll` 缺失则脚本直接失败。
- `Qt6Network.dll` 等禁用模块若在 `windeployqt` 之后仍存在，`deploy.cmd` 尝试
  删除并做二次存在检查，仍存在（例如被占用）则失败退出。

`windeployqt` 依据可执行文件的导入表部署，通常只会带入实际使用的 Qt 模块；
`deploy.cmd` 仍会做一次白/黑名单校验，防止不同 Qt 版本的默认行为差异，也防止
构建配置变化时静默带回网络模块。

## 5. `deploy.cmd` 草稿用法

```bat
call packaging\windows\deploy.cmd <QtShot.exe 路径> <新的或空的暂存目录>
rem 示例：
call packaging\windows\deploy.cmd build-a\bin\QtShot.exe dist\QtShot
```

行为：

1. 校验 `QtShot.exe`、`windeployqt.exe` 存在（Qt 目录取 `QTDIR`，默认第 2 节的
   工具链路径）。失败退出码 1。
2. 暂存目录必须是**新的或空的**；非空直接报错，不自动删除任何目录树（重做前
   请手动清理或换目录）。
3. 复制 `QtShot.exe` 后调用：
   `windeployqt --release --no-translations --no-system-d3d-compiler --no-opengl-sw --no-quick-import --compiler-runtime --dir <stage> <stage>\QtShot.exe`
   - `--no-quick-import` / `--no-translations` 避免无关内容；未使用 `--no-network`
     之类不确定的开关，禁用模块由脚本显式清理与校验。
   - 若所用 Qt 版本的 `windeployqt` 不接受 `--compiler-runtime`，请去掉该开关，
     并在安装包中附带 VC++ 运行库或声明系统前提（在第 8 节记录实际结果）。
4. 校验 `sqldrivers\qsqlite.dll` 存在；删除非 SQLite 驱动；删除并断言禁用模块
   不存在。
5. 若未见 `vcruntime140.dll`，仅打印警告（不自动去 VS 目录抓取运行库）。

退出码：0 成功；1 部署/校验失败；2 用法错误。脚本为 ASCII 文本，控制台输出
为英文，避免 `cmd.exe` 代码页导致中文乱码。

## 6. 部署后验证

在 VS 2022 x64 开发者命令提示符（或加载了 VS 环境的终端）中执行：

```powershell
$stage = 'D:\MyData\pixpin-prd\qtshot\dist\QtShot'
$forbidden = 'Qt6Network.dll','Qt6Quick.dll','Qt6Qml.dll','Qt6QuickWidgets.dll',
             'Qt6WebChannel.dll','Qt6WebEngineCore.dll','Qt6WebEngineWidgets.dll'
foreach ($name in $forbidden) {
    if (Test-Path (Join-Path $stage $name)) { throw "forbidden module present: $name" }
}
foreach ($name in 'QtShot.exe','Qt6Core.dll','Qt6Gui.dll','Qt6Widgets.dll','Qt6Sql.dll',
                  'platforms\qwindows.dll','sqldrivers\qsqlite.dll') {
    if (-not (Test-Path (Join-Path $stage $name))) { throw "missing runtime file: $name" }
}
# 递归检查所有 exe/dll 的导入表，确认没有任何二进制依赖 Qt6Network.dll
Get-ChildItem $stage -Recurse -Include *.exe,*.dll | ForEach-Object {
    $deps = & dumpbin /nologo /dependents $_.FullName
    if ($deps -match 'Qt6Network\.dll') { Write-Error "imports Qt6Network: $($_.FullName)" }
}
# 文件版本/产品版本应与安装包和关于页一致（版本资源由 lead 的构建配置决定）
Get-ChildItem $stage -Filter QtShot.exe | ForEach-Object { $_.VersionInfo | Format-List FileVersion,ProductVersion }
```

另需在干净的 Windows 10/11 x64 机器（未安装 Qt / 未安装 VC++ 开发工具）上
直接运行暂存目录中的 `QtShot.exe`，确认没有 “找不到 Qt6xxx.dll / 无法定位
程序输入点” 之类的启动错误，并人工核对：托盘图标、首次启动引导、设置页、
贴图保存与再次启动后的恢复（验证 `sqldrivers\qsqlite.dll` 已生效）。

## 7. Inno Setup 打包步骤

同目录的 `QtShot.iss` 是可直接用 `ISCC.exe` 编译的**草稿**，默认值如下：

- `AppId`：草稿中为占位 GUID `{{8D6E4D2A-6B9F-4E2B-9C3A-3F5D7E1B2C4A}`。**首次发布前
  替换为项目自己的 GUID 并永久保持不变**（同一 AppId 才能覆盖升级）。
- `AppName=QtShot`，版本 `0.1.0`（用 `/DMyAppVersion=` 覆盖），显示版本
  `QtShot 0.1.0`。
- `PrivilegesRequired=lowest`：默认按当前用户安装到
  `{localappdata}\Programs\QtShot`，不需要管理员权限；若负责人希望装到
  `Program Files`，需改为 `admin` 并同步调整 `DefaultDirName`。
- `ArchitecturesAllowed=x64compatible`、
  `ArchitecturesInstallIn64BitMode=x64compatible`：仅 x64。
- 文件：`StageDir\*` 全部递归安装（含 `platforms`、`styles`、`imageformats`、
  `sqldrivers` 及运行库、许可证目录）；安装时可关闭正在运行的 QtShot 进行覆盖。
- 快捷方式：开始菜单（QtShot、卸载快捷方式）+ 可选桌面快捷方式（默认不勾选）。
- 卸载：删除本应用的 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 值
  `QtShot`；随后询问是否一并删除实际用户数据目录（`AppPaths::configDir()`/`dataDir()`；本机实测为
  `%USERPROFILE%\AppData\LocalLow\QtShot`，设置、贴图数据库、
  贴图 PNG、日志）。默认按钮为 “否”（保留数据）；用户选择 “是” 才
  `DelTree`。不使用 `[UninstallDelete]` 无条件删除用户数据。
- 升级覆盖：不删除用户数据；安装器只覆盖 `{app}` 下文件；`CloseApplications=yes`。
- 签名：草稿未启用 `SignTool`。负责人在发布环境配置证书后，在 `[Setup]` 增加
  `SignTool=...` 并同时对安装包与其中的 exe/dll 签名（证书和密钥绝不进仓库）。

编译：

```bat
iscc /DStageDir=dist\QtShot /DMyAppVersion=0.1.0 packaging\windows\QtShot.iss
rem 产物：dist\installer\QtShot-0.1.0-x64-setup.exe
```

如果使用 Inno Setup IDE：新建脚本 → 用 `QtShot.iss` 内容替换 → 确认
`StageDir` 指向第 5 节的暂存目录 → Compile。`QtShot.iss` 内文案为英文 ASCII
（避免 `.iss` 文件 BOM 编码问题）；本地化中文时请以 UTF-8 BOM 保存，并在干净
虚拟机验证卸载对话框中文显示正常。草稿未设置 `SetupIconFile`（仓库暂无正式
`.ico`），负责人提供图标后可加入。

## 8. 干净机验收清单（发布前必须执行并留存记录）

| # | 场景 | 预期 |
| --- | --- | --- |
| 1 | 干净 Win10/Win11 x64 虚拟机安装 | 成功；无需预装 Qt / VC++ |
| 2 | 安装目录检查 | 无 `Qt6Network.dll`、无 Quick/Qml/WebEngine；含 `sqldrivers\qsqlite.dll` |
| 3 | 首次启动 | 引导出现一次；托盘常驻；无缺失 DLL 弹窗 |
| 4 | 全局热键 Ctrl+1/2/3 | 截图覆盖层 / 贴图 / 恢复上次贴图；在设置中改绑后生效（真实桌面验证项，Agent A 本轮未实测） |
| 5 | 开机启动 | 默认关；开关后 `HKCU\...\Run\QtShot` = 带引号的当前 exe 路径；关闭后值删除 |
| 6 | 单实例 | 二次启动不产生第二个常驻实例，而是唤醒并显示主窗口/引导（真实桌面验证项） |
| 7 | 覆盖升级（同版本号重装、更高版本） | 设置、贴图、日志保留；不重复弹首次引导 |
| 8 | 卸载选保留 | 程序与快捷方式删除；实际用户数据目录（本机实测 `%USERPROFILE%\AppData\LocalLow\QtShot`）保留；Run 值清除 |
| 9 | 卸载选删除 | 程序删除；实际用户数据目录被删除（若用户设置了 `QTSHOT_CONFIG_DIR` / `QTSHOT_DATA_DIR` 环境变量覆盖，安装器不会删除这些自定义目录，需在说明中告知） |
| 10 | 版本一致性 | 关于页版本 = 安装包版本 = `QtShot.exe` 文件版本 |
| 11 | 签名验证（如已签名） | `signtool verify /pa /v` 通过 |

每一轮发布把实际命令、机器环境、结果、截图/日志保存到发布记录中；未执行或
失败的项目必须如实标注，不能以 “脚本已写好” 代替验收。

## 9. 已知限制与待补齐

- `deploy.cmd`、`QtShot.iss` 均为草稿，**未在本轮实际运行/编译**；原因：
  `QtShot` 完整应用目标由其他 Agent 并行实现、尚未产出可用的 Release 可执行
  文件，且本机 `windeployqt.exe --help` 因环境临时文件错误无法执行。
- 许可证合规（Qt LGPLv3 动态链接义务、第三方组件清单、NOTICE）与代码签名
  证书由发布负责人负责；本目录不提供法律文本或证书。
- 运行库部署方式（`--compiler-runtime` 的可用性、是否需附 VC_redist.x64.exe）
  需在实际 Qt 6.8.3 环境确认后定稿。
- `QtShot.iss` 的占位 GUID、安装器图标、安装器文案、发布者名称需负责人确认。
- 应用数据路径按 `src/contracts/AppPaths.h`：默认 `configDir()`/`dataDir()` 为
  `QStandardPaths::GenericConfigLocation` / `GenericDataLocation` + `/QtShot`
  （本机实测为 `%USERPROFILE%\AppData\LocalLow\QtShot`，不要硬编码为 `%LOCALAPPDATA%`），并支持 `QTSHOT_CONFIG_DIR` /
  `QTSHOT_DATA_DIR` 覆盖；打包脚本不处理这些覆盖目录。
- 自动启动注册表值名称为 `QtShot`，位于
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`（见
  `src/platform/win/AutoStartService.h`）；安装器本身不写入该值，由应用的
  开机启动开关管理，卸载器只清除本应用的该值。
