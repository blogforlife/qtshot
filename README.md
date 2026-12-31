# QtShot

QtShot 是一个从零实现的 Windows 桌面轻量截图工具（工作名，版本 0.1.0）。它按
[基础版 PRD](docs/product/PixPin_Basic_PRD_V1.0.md) 的基础范围实现，但不是 PixPin 的安装包、品牌或二进制。

## 项目文档

- **产品需求**：[基础版 PRD（Markdown）](docs/product/PixPin_Basic_PRD_V1.0.md) · [DOCX](docs/product/PixPin_Basic_PRD_V1.0.docx) · [PDF](docs/product/PixPin_Basic_PRD_V1.0.pdf)；[全量 PRD（Markdown）](docs/product/PixPin_PRD_V1.0.md) · [DOCX](docs/product/PixPin_PRD_V1.0.docx) · [PDF](docs/product/PixPin_PRD_V1.0.pdf)
- **规划与分工**：[4-Agent 实施计划](docs/planning/QtShot_Qt_4Agent_实施计划.md) · [4-Agent 启动提示词](docs/planning/QtShot_4Agent_启动提示词.md) · [任务清单 CSV](docs/planning/QtShot_backlog.csv)
- **技术依据**：[PixPin 3.7.4.8 技术框架分析](docs/analysis/PixPin_3.7.4.8_技术框架分析.md)
- **验收记录**：[验收报告](docs/acceptance/lead_acceptance.md) · [最终测试日志](docs/acceptance/final-tests.log)

## 三个主流程

1. **截图 → 框选/窗口选择 → 标注或遮挡 → 复制 / 保存 / 快速保存 / 贴图**
2. **剪贴板图片 → 置顶贴图 → 移动 / 缩放 / 旋转 / 翻转 / 不透明度 / 锁定**
3. **贴图关闭入历史 → `Ctrl+3` 恢复 → 设置、快捷键与启动恢复**

## 技术栈

- C++20、Qt 6.8 Widgets、CMake、Ninja、MSVC 2022 x64
- 仅链接 Qt Core / Gui / Widgets / Sql 与系统库；不链接 QtNetwork、QtQuick、QtWebEngine
- 截图：Windows 桌面 DC `BitBlt`；标注：`QGraphicsView` 文档加独立合成器
- 贴图元数据：SQLite（QSQLITE 插件）；设置：版本化 JSON
- 测试：Qt Test + CTest；所有离线测试使用临时数据和 `QT_QPA_PLATFORM=offscreen`

## 目录

| 目录 | 所有者 | 内容 |
| --- | --- | --- |
| `src/contracts/` | lead | 冻结接口：平台、画布、输出、贴图、Overlay、路径 |
| `src/platform/win/` | Agent A | 屏幕采集、窗口候选、全局热键、剪贴板、开机启动、单实例 |
| `src/overlay/` | Agent B | 截图会话状态机、冻结遮罩、选区、放大镜、工具栏宿主 |
| `src/annotation/`, `src/compositing/`, `src/output/` | Agent C | 标注工具、唯一合成器、PNG/JPEG 输出与剪贴板 |
| `src/pin/`, `src/settings/` | Agent D | 贴图窗口与生命周期、设置存储与设置窗口 |
| `src/app/` | lead | 应用入口、托盘、引导、模块接线 |
| `tests/` | 各 Owner | 单元/组件测试 |
| `docs/product/`, `docs/planning/`, `docs/analysis/` | lead | 产品 PRD、实施计划与任务清单、技术框架分析 |
| `docs/acceptance/` | Agent D + lead | 验收矩阵与证据（不伪造人工门禁） |

## 本机构建与运行

工具链：

- Qt 6.8.3 MSVC 2022 x64：`D:\MyData\toolchains\Qt\6.8.3\msvc2022_64`
- Visual Studio 2022 Community（含 CMake / Ninja）

构建（Release）：

```powershell
cd D:\MyData\pixpin-prd\qtshot
.\scripts\build.cmd
```

`build.cmd` 会切入 UTF-8 代码页（`chcp 65001`），使 Ninja 正确记录 MSVC 的头文件依赖；如果
`build` 目录是在这项修复之前创建的，请删除整个构建目录后重新配置，否则修改头文件后可能不会
重编依赖它的源文件。

运行（开发构建，需要 Qt 的 `bin` 在 PATH 中）：

```powershell
$env:PATH = "D:\MyData\toolchains\Qt\6.8.3\msvc2022_64\bin;$env:PATH"
.\build\bin\QtShot.exe
```

独立运行的部署目录由 `scripts\deploy.cmd` 生成（见 `dist\QtShot\QtShot.exe`），其中已包含
Qt 运行时、MSVC 运行时、`platforms\qwindows.dll`、图像插件与 `sqldrivers\qsqlite.dll`，
不包含 QtNetwork/Quick/WebEngine 等未使用模块。进入 `dist\QtShot\` 直接运行 `QtShot.exe`
即可。
`deploy.cmd` 会把 `TEMP`/`TMP` 指向仓库内的 `build\deploy-tmp` 再调用 `windeployqt`，因为部分
受管电脑会按可执行文件所在路径限制它写入用户临时目录；可用 `QTSHOT_DEPLOY_TMP` 覆盖该暂存目录。
同内容的免安装压缩包位于仓库根目录 `QtShot_portable_0.1.0_win64.zip`（SHA-256
`E6BB2242B40674FAE38682F3D44D986F914824F9735D88D3D6FD710D90E062BC`，共 21 个文件，
包内 `QtShot.exe` 的 SHA-256 为 `7168B4AD79AAFE503C635AC55AD9C5E1072FB8BE44626DC12DF16C13339FE866`，
同文件也位于
`dist\QtShot-portable-0.1.0-win64.zip`）；解压后保留 `QtShot\` 目录并运行其中的 `QtShot.exe`。
该包尚未做代码签名，也尚未附带 Qt LGPLv3 等第三方许可证文本，正式外发前需要由发布负责人补齐。

测试：

```powershell
.\scripts\test.cmd
```

测试覆盖平台/热键/窗口映射、Overlay 会话与选区、标注合成与输出、贴图与设置持久化；离屏
用例使用 `QT_QPA_PLATFORM=offscreen` 与临时数据目录。

## 默认使用方式

| 场景 | 快捷键 / 操作 |
| --- | --- |
| 开始截图 | `Ctrl+1`；或左键单击托盘图标 |
| 贴出剪贴板图片 | `Ctrl+2` |
| 恢复最近关闭的贴图 | `Ctrl+3` |
| 框选 / 窗口选择 | 拖动；悬停窗口后单击；`Tab` 切换重叠窗口 |
| 取消截图 | `Esc` / 右键（会先退出文字编辑、绘制工具、对象选择） |
| 复制 / 另存为 / 快速保存 / 贴图 | `Enter` 或 `Ctrl+C` / `Ctrl+S` / `Ctrl+Shift+S` / `Ctrl+T` |
| 标注撤销 / 重做 | `Ctrl+Z` / `Ctrl+Y`；Delete 删除选中对象 |
| 贴图缩放 / 不透明度 | 滚轮 / `Ctrl+滚轮`；方向键移动，`Shift+方向键` 加速 |
| 锁定贴图 / 销毁确认 | `L` / `Ctrl+D`（对话框默认取消） |

设置窗口（托盘菜单）可改三项热键、开机启动、放大镜、启动恢复、快速保存目录与格式、
记住上次手动保存目录、历史数量（10–500），并可恢复默认、清空历史、打开数据目录与重看引导。
手动保存（`Ctrl+S`）默认从系统图片目录开始；“记住上次手动保存目录”开启时会记住上次成功的手动保存目录，
关闭时每次手动保存都从系统图片目录开始。如果默认图片目录或记住的目录无法写入（例如受管电脑按可执行文件
位置限制图片/桌面写入），手动保存框会自动从可用目录中选择起点，优先已存在且可写的自定义快速保存目录，
否则使用应用数据目录下的 `screenshots` 或系统临时目录下的 `QtShot`；保存成功的提示会显示**实际文件路径**并
注明已自动改用可写目录。若已有保存目标本身不可写，仍会显示 Windows 的错误或权限提示。快速保存
（`Ctrl+Shift+S`）使用独立目录，不会改变手动保存记忆；自定义快速保存目录不可写时明确报错，不会悄悄改写到
其他目录。默认桌面上的 `桌面\QtShot` 不可写时，快速保存默认目录改为应用数据目录下的 `screenshots`。

## 数据位置

- 配置：`AppPaths::configDir()`，即 Qt `GenericConfigLocation` 下的 `QtShot`；本机实测为
  `%USERPROFILE%\AppData\LocalLow\QtShot\settings.json`（可用 `QTSHOT_CONFIG_DIR` 覆盖）
- 贴图数据库、贴图 PNG 与默认回退截图：`AppPaths::dataDir()`，即 Qt `GenericDataLocation` 下的 `QtShot`；
  本机实测为 `%USERPROFILE%\AppData\LocalLow\QtShot\`（可用 `QTSHOT_DATA_DIR` 覆盖）
- 快速保存：桌面可写时默认 `桌面\QtShot\`，否则使用 `<dataDir>\screenshots`；可在设置中修改，**不会**覆盖已有文件
- 测试/冒烟运行用 `QTSHOT_CONFIG_DIR`、`QTSHOT_DATA_DIR` 指向临时目录，避免污染用户数据

## 范围与已知限制

第 1 个可运行版本聚焦 Windows 基础闭环；以下不是本版本能力：账号/会员、云同步/分享、
在线更新、广告/遥测、macOS 构建、延迟截图、录屏/GIF、长截图、OCR/翻译/表格/公式/文档识别、
截图拼接、贴图分组/批量操作、自定义字体/色盘、标注旋转/多选。贴图跨重启恢复按基础 PRD
采用“成功提交的 active 记录恢复、history 不自动打开”的规则；未覆盖的验收与人工门禁在
`docs/acceptance/` 中如实列出。
