# PixPin 3.7.4.8 Windows 版技术框架分析

> 分析对象：`C:\Users\moonl\Downloads\PixPin_win_3.7.4.8.zip`  
> 分析方法：PE 头、导入表、导出符号、文件版本信息及随包文件的静态检查；未运行主程序、未安装、未分析网络行为。  
> 说明：以下“推断”均为基于包内证据的工程判断，不等同于官方技术白皮书。

## 1. 一句话结论

**PixPin 是原生 Windows x64 的 C++/Qt 5 桌面应用，GUI 主栈为 Qt 5.15.13 Widgets（Graphics View 图形画布 + 自定义 QWidget 控件 + QSS 样式），使用 MSVC 工具链；业务按多个自研 `Pix*.dll` 拆分。** 它不是 Electron、Tauri、.NET/WPF、Flutter，也不是 Qt Quick/QML 界面。

除界面框架外，包内还有一条完整的本地 AI/CV 与音视频技术栈：ONNX Runtime 1.31.1、OpenCV 4.13.0、Caffe/ONNX 模型、PyTorch 导出的模型、Windows Media Foundation、自研编解码模块，以及 QtMultimedia、SQLite、OpenSSL、Crashpad（Sentry Native）等。

## 2. 核心证据

| 层面 | 结论 | 包内证据 |
|---|---|---|
| 进程与架构 | Windows x64 原生可执行文件 | `PixPin.exe`：PE machine `0x8664`、subsystem 2（GUI）、非 .NET |
| 编译工具链 | C++，MSVC x64 | 链接器版本 14.44（VS 2022 工具链代际）；第一方 `Pix*.dll` 同为 14.44；导入 MSVC C++ 修饰名；随包分发 VC 运行库 |
| GUI 框架 | Qt 5.15.13，Qt Widgets | `Qt5Core/Gui/Widgets.dll` 版本 5.15.13.0；主程序直接导入 1,837 个 `Qt5Widgets` 符号；`plugins\platforms\qwindows.dll` |
| 画布/标注 | Qt Graphics View Framework | 主程序大量导入 `QGraphicsView`、`QGraphicsScene`、`QGraphicsItem`、`QGraphicsPixmapItem` 等；`PixActionsBar` 等模块直接依赖 Qt Widgets |
| 界面定制 | 自定义控件 + QSS 主题 | `PixStyle`、`PixWidget`、`PixWidget2`、`PixActionsBar` 等模块；`PixStyle` 导出 `loadMainQss` 类符号；`plugins\styles\qwindowsvistastyle.dll` |
| QML 情况 | 不是 QML/Qt Quick 界面 | 有 `Qt5Qml.dll`，但主程序只直接导入 `QJSEngine`/`QJSValue` 相关符号；无 `Qt5Quick.dll`、无 QQml/QQuick 直接导入、无 QML 插件；更可能是内嵌 JS 引擎（用途仅能推断） |
| 本地数据 | Qt SQL + SQLite | 主程序直接导入 Qt5Sql 23 个符号；包内含 `plugins\sqldrivers\qsqlite.dll` |
| 网络 | Qt5Network + OpenSSL 1.1 ABI | 业务模块依赖 `Qt5Network.dll`；随包 `libssl-1_1-x64.dll`、`libcrypto-1_1-x64.dll` |
| 图像处理 | OpenCV + 自研视觉模块 | `opencv_core4130.dll`、`opencv_imgproc4130.dll`（4.13.0）；`PixVision.dll`、`PixImageFormats.dll` |
| AI 推理 | 本地 ONNX Runtime；模型侧含 PyTorch、Caffe | `onnxruntime.dll` 1.31.1；`paragraph_recognition.onnx` 头部记录 producer=pytorch、producer_version=2.11.0；`detect.caffemodel/prototxt`、`sr.caffemodel/prototxt` |
| 音视频 | QtMultimedia + Windows Media Foundation + 自研模块 | `Qt5Multimedia.dll`；`PixMovie.dll`、`PixAVCodec.dll`；主程序导入 `MF.dll`、`MFPlat.dll`、`MFReadWrite.dll` |
| 系统集成 | Win32/WinRT、全局快捷键、壳扩展 | `PixWin32CaptureCore.dll` 仅依赖系统库并延迟加载 `d3d11.dll`；`qxtglobalshortcut.dll`；`PixPinContextMenuExt.dll` 与 `.msix` |
| 崩溃采集 | Sentry Native（Crashpad） | `crashpad_handler.exe` 版本 0.17.5，产品信息含 “Sentry Native SDK” |
| 分发形态 | 便携式压缩包 | 147 个条目，根目录 `PixPin\`；无 `setup.exe`，自带 `unzip.exe`/`zip.exe` |

### 2.1 为什么可以排除常见“套壳”框架

包内与 PE 导入表中均未发现以下技术栈的活动痕迹：

| 技术栈 | 否定依据 |
|---|---|
| Electron | 无 `electron.exe`、无 `app.asar`；主程序直接链接 Qt5 Widgets，而非 Chromium/Node 嵌入 |
| WebView2 / Web UI | 无 `WebView2Loader.dll`；无 WebEngine 模块；界面为 Qt Widgets 控件 |
| Qt WebEngine / QML/Qt Quick | 无 `Qt5WebEngineCore.dll`、无 `Qt5Quick.dll`、无 QML 插件目录 |
| .NET / WPF / WinForms | 无 CLR/COM descriptor，非 .NET 程序集；无 `coreclr.dll`、`hostfxr.dll` |
| Flutter | 无 `flutter_windows.dll`；无 Flutter 运行时 |
| Tauri / Node | 无 `node.dll`、无 Tauri 痕迹；主程序为 C++/MSVC 与 Qt ABI |

> 注：`Qt5Qml.dll` 的存在不等于 QML 界面。这里区分的是“链接了 QML 的 JS 引擎”与“使用 Qt Quick 构建界面”，证据指向后者不成立。

## 3. 架构拆解

### 3.1 原生外壳与模块化 DLL

`PixPin.exe` 为 7.6 MB 的主程序，主要业务实现在同目录的 `Pix*.dll` 中。这些模块全部是 64 位 PE、同一代 MSVC 链接器（14.44），且绝大多数链接 Qt5 Widgets。它们不是简单第三方插件，而是第一方按职责拆分的 C++ 模块。

从导入/导出符号和依赖关系可归为以下层：

| 层 | 代表模块 | 可见职责 |
|---|---|---|
| 主控件/界面 | `PixWidget.dll`、`PixWidget2.dll`、`PixActionsBar.dll`、`PixStyle.dll`、`PixPinIcon.dll` | 主界面控件、动作工具栏、图标、样式/主题；`Widget2` 被主程序导入 746 个符号 |
| 截图与视觉 | `PixWinCapture.dll`、`PixWin32CaptureCore.dll`、`PixScreenManager.dll`、`PixVision.dll`、`PixImageFormats.dll`、`PixColorPalette.dll` | 屏幕采集、屏幕/窗口管理、图像处理、二维码/图像格式、取色 |
| 画布与交互 | `PixWidget`/`Widget2`、`PixKeyMouse.dll`、`PixWindowNotify.dll`、`PixLottie.dll` | 标注画布、键鼠与窗口事件、动效 |
| 配置与数据 | `PixConfiguration.dll`、`PixUtils.dll`（Qt SQL）、`PixDownload.dll`、`PixProgramManage.dll` | 设置、本地数据库、下载与程序管理 |
| 识别与 AI | `PixModelRunner.dll`、`PixOCR2.dll`、`PixFormulaRec.dll`、`PixLatex2MathML.dll` | 模型运行、OCR、公式识别、LaTeX→MathML→OMML/DOCX 转换 |
| 录屏与媒体 | `PixMovie.dll`、`PixAVCodec.dll` | 录屏、录音、摄像头、多媒体编辑/编码 |
| 账号与运营 | `PixAuth.dll`、`PixNetwork.dll`、`PixStat.dll`、`PixNotification.dll` | 登录/会员/能力管理、网络、统计、通知 |
| 引导与辅助 | `PixPinTutorial.dll`、`PixSystemUtils.dll` | 新用户引导、系统工具 |
| 壳扩展 | `PixPinContextMenuExt.dll`、`PixPinContextMenu.msix` | Windows 上下文菜单集成 |

**工程判断：** 模块拆分粒度很细，UI 组件与业务层次清晰；但 `PixNetwork`、`PixAuth`、`PixConfiguration`、`PixStat` 等非 UI 模块也直接依赖 `Qt5Widgets`，说明 Qt Widgets 的耦合较深。若未来迁移 Qt 6，这会是工作量的一部分。

### 3.2 GUI 与画面渲染

- 主框架为 **Qt Widgets**，配合 `QMainWindow`/`QDialog`/自定义 `QWidget` 使用，属于传统桌面保留模式控件体系，而非声明式 QML。
- 标注/贴图画布大量使用 **Qt Graphics View Framework**（`QGraphicsScene`/`QGraphicsView`/`QGraphicsItem` 等）；这一组合适合处理可选取、可变换的图元对象。
- 界面主题混合了 Windows 原生风格插件与自研 QSS 样式（`PixStyle`）。
- 随包带 Qt ANGLE 运行时（`libEGL.dll`、`libGLESv2.dll`、`D3Dcompiler_47.dll`）。这是 Qt 的 OpenGL/GLES 支持组件；**仅凭它的存在不能断言主界面使用 OpenGL 渲染**，Qt Widgets 通常仍以 raster 绘制路径为主。
- `PixLottie.dll` 的导出符号显示其用 QPainter 渲染 Lottie 动画，用于应用内动效/引导动画。

### 3.3 截图、图像与系统能力

- `PixWinCapture.dll` 依赖 `PixWin32CaptureCore.dll`；后者除系统/WinRT 运行库外仅延迟导入 `d3d11.dll`，表明采集核心是 **原生 Windows 层**而非 Qt 跨平台抓屏。
- `PixPin.exe` 还导入 `dwmapi` 等系统 DLL，涉及窗口/桌面合成；`PixScreenManager` 负责多屏管理。
- `PixVision.dll` 的符号包含二维码解码、颜色空间变换、模糊/缩放、图像切分等；配合 OpenCV 和自定义 `PixImageFormats`，形成图像处理底座。
- 全局快捷键由 `qxtglobalshortcut.dll` 提供；底层键鼠与窗口通知由 `PixKeyMouse.dll`、`PixWindowNotify.dll` 处理。

### 3.4 本地 AI / OCR / 公式识别

这是该版本除 Qt 外最重的一条技术栈：

- **推理运行时：** `onnxruntime.dll` 文件版本 1.31.1，说明至少部分模型通过 ONNX Runtime 在本机推理。
- **视觉基础库：** OpenCV 4.13.0 的 core 与 imgproc 模块随包分发。
- **模型侧：**
  - `model\paragraph_recognition.onnx`（约 3.0 MB）：文件头记录 `producer_name=pytorch`、`producer_version=2.11.0`，即模型由 PyTorch 2.11.0 导出为 ONNX 的间接证据。
  - `detect.caffemodel` + `detect.prototxt`、`sr.caffemodel` + `sr.prototxt`：Caffe 格式的模型与网络配置，可能用于区域检测与超分辨率（具体用途按文件名为推断）。
  - 两个以哈希命名的 `.bin`（约 9.9 MB、21.2 MB）：非明文头部，可能是经过保护/编码的模型权重，静态上不能确定格式与用途。
- **封装层：** `PixModelRunner.dll` → `PixOCR2.dll`；公式侧 `PixFormulaRec.dll` 依赖 `PixLatex2MathML.dll`。后者的导出符号包含 `Latex2MathML`、`MathML2OMML`、`OMML2Docx`，指向公式识别结果可转为 Word 可用的 OMML。

**判断：** OCR 等识别能力有随包模型和推理运行时，至少部分视觉推理在本机执行；这不等于“所有功能都离线”，因为账号、通知、下载等模块确实联网，公式识别模块也依赖网络与鉴权组件。具体哪些识别路径使用本地或云端、模型准确率与输入预处理方式，无法仅凭静态包确认。

### 3.5 录屏与多媒体

实际安装包包含完整录屏相关栈，而不仅是截图：

- `PixMovie.dll` 依赖 `Qt5Multimedia.dll`，并链接自研 `PixAVCodec.dll`；导出符号包含多轨录制、录音、摄像头控件、录制按钮、模式面板等（如 `PixMultiTrackRecorder`、`CameraCtrlWidget`、`RecordModePanel`）。
- `PixAVCodec.dll` 的导出符号包含 H.264/FFV1 编解码、PNG/GIF/WebP 编码、音视频混合等。
- 主程序导入 `MF.dll`、`MFPlat.dll`、`MFReadWrite.dll`，说明使用 **Windows Media Foundation** 做系统媒体支持；配合 QtMultimedia 插件（`wmfengine`、`dsengine`、WASAPI 音频插件）组成媒体后端。
- 因此，录屏/录音/摄像头是该版本的真实能力域；本文不展开其业务细节。

### 3.6 账号、商业能力、统计与更新

静态符号显示，该版本还包含以下“运营型”能力：

- `PixAuth.dll`：登录、VIP/会员、试用、购买/能力管理等符号；
- `PixStat.dll`：`PixTrack` 等统计/心跳事件；
- `PixDownload.dll` + `PixProgramManage.dll`：下载、自更新/程序管理；
- `PixNetwork.dll`：QtNetwork 请求，配合 OpenSSL 1.1 ABI 网络库；
- `crashpad_handler.exe`（Sentry Native SDK 0.17.5）：崩溃采集与上报。

> **与截图产品分析的关系：** 这些模块证明商业版 PixPin 不止“截图—标注—贴图”；它还覆盖录屏、OCR、公式识别、登录/会员、统计上报、自动下载等。之前的基础版 PRD 是有意裁剪后的 V1.0 建议范围，不应被反向理解为该安装包的真实功能清单。

## 4. 工程特点与启示

1. **框架选型稳定但偏保守。** 本次分析的 3.7.4.8 版本仍使用 Qt 5.15.13，而非 Qt 6。好处是大量既有 C++/Widgets 代码可直接继承；代价是新系统适配、HiDPI、安全修复与 Qt 6 迁移会成为中长期成本。
2. **“Qt Widgets 为主 + 原生平台模块”的混合模式。** 跨平台 UI 框架之上，把屏幕捕获、Windows API、Media Foundation 等重能力留在原生 C++，性能和可控性更好，但代码与 Windows 强绑定；该包只有 x64 Windows 版本。
3. **自研模块多，依赖 Qt 面广。** 业务模块拆分充分，但 Qt Widgets 不仅存在于 UI 层，也渗入网络、配置、账号等模块，说明 Qt 是应用骨架而非简单皮肤层。
4. **不是“纯工具”，而是带账号/商业化的桌面端。** 若按该包的真实范围写 PRD，登录/会员/VIP、统计、在线下载、录屏、OCR、公式识别都需要单独立项；若目标是做轻量 V1.0，则必须在 PRD 中明确“非目标”，避免把实际版本的隐含能力误当成首版要求。
5. **AI 是本地部署优先。** 从 ONNX Runtime、OpenCV 与随包模型可以确认其具备本机视觉推理能力；若要对标，需要将模型体积、CPU/GPU 兼容性、推理耗时与模型许可证纳入技术方案，而不仅是 UI 功能。
6. **许可证不可从二进制判定。** Qt 5.15 为商业/LGPL 双许可体系，OpenCV、ONNX Runtime 等其他第三方组件也各有许可条件。包内文件不足以判断 PixPin 实际采用何种授权，需要查其关于页/许可证文件或向厂商确认。

## 5. 模块与第三方组件速查

| 组件/模块 | 作用 | 判定依据 |
|---|---|---|
| Qt 5.15.13（Core/Gui/Widgets/Qml/Network/Multimedia/Sql/Svg/……） | UI、事件、网络、多媒体、数据等基础框架 | DLL 版本信息 + 导入表 + 插件目录 |
| MSVC x64 运行库（14.44 工具链） | 编译与运行 | PE 链接器版本、导入 VC 运行库、C++ 修饰符号 |
| Qt Graphics View | 标注/画布图形对象 | `QGraphicsView`/`QGraphicsScene` 等导入 |
| Qt SQL + SQLite | 本地数据（历史/配置等） | `qsqlite.dll` + `Qt5Sql` 导入 |
| OpenSSL 1.1 ABI | TLS/加密 | `libssl-1_1-x64.dll`、`libcrypto-1_1-x64.dll` |
| qxtglobalshortcut | 全局快捷键 | 独立 DLL，主程序加载 |
| OpenCV 4.13.0 | 图像处理 | `opencv_core4130.dll`、`opencv_imgproc4130.dll` |
| ONNX Runtime 1.31.1 | 本地模型推理 | `onnxruntime.dll` 版本信息；模型文件 |
| PyTorch 2.11.0（导出侧） | ONNX 模型来源 | `paragraph_recognition.onnx` 的 producer 元数据 |
| Caffe 模型文件 | 检测/超分等候选模型 | `detect.caffemodel`、`sr.caffemodel` 及 `.prototxt` |
| Windows Media Foundation | 音视频系统后端 | `MF.dll`、`MFPlat.dll`、`MFReadWrite.dll` 导入 |
| QtMultimedia | 多媒体播放/采集 | `Qt5Multimedia.dll`、媒体插件 |
| Sentry Native / Crashpad 0.17.5 | 崩溃采集 | `crashpad_handler.exe` 版本/产品信息 |
| MSIX 上下文菜单扩展 | Windows Shell 集成 | `PixPinContextMenu.msix`、`PixPinContextMenuExt.dll` |

## 6. 静态分析边界

- 未执行 `PixPin.exe`，因此无法实测性能、渲染路径、联网行为或 OCR 准确率；上述功能归因来自导入/导出符号、文件名、版本资源和字符串证据。
- “本地推理”指模型与推理运行时随包存在，不能据此排除某些功能同时使用云端服务。
- 两个哈希命名 `.bin` 的具体格式、`detect`/`sr` 模型的实际业务用途、Qt5Qml 的 JS 用途均未运行验证。
- 文件版本为 3.7.4.8，只代表该压缩包，不代表 PixPin 当前或后续版本。
- 本文仅供技术调研与产品分析，不构成对第三方软件的反向工程建议或授权判断；许可证结论需另行核实。
