# Gloria in Excelsis Deo 简体中文汉化与免 CD 兼容补丁

本项目针对韩国经典 RPG《그녀의 기사단: Gloria in Excelsis Deo》（《她的骑士团：荣耀归于至高之神》，Windows 32 位韩文 v4.0.0 / 2005 复刻版）提供简体中文（`zh-CN`）汉化工具链、免 CD + 本地 BGM 方案以及现代 Windows 10/11 兼容层。

> **当前状态**：免 CD、自研 16 位 RGB565 DirectDraw 缩放兼容层、免转区中文 GDI 渲染及序章 PoC 已在 Windows 10/11 日文区域环境下实机验证通过；全量脚本与内置 UI 文本正在批量汉化与构建中，全流程实机验收尚未完成。

## 支持的原始版本

完整输入清单与 SHA-256 校验值记录在 [manifest/inputs.json](manifest/inputs.json)。构建与运行时补丁严格校验原版文件字节，不匹配的版本会安全跳过补丁：

- 光盘主程序：`hergloria.exe` v4.0.0（1,428,992 字节，SHA-256 `13fb74e21ac31ce7cd16f56ba3843eb448778b723672f4f1baf0b4bfaf7f43c8`）
- 运行时补丁针对的主程序：`hergloria.exe` v4.0.3（1,430,528 字节，SHA-256 `f53cd71ac0a49e28767a681e74fd6fc983fdf5bc97e44d30721dee3fc19e69ed`），即官方 4.0.1–4.0.2a 补丁 + 民间 4.0.3 修正版，随补丁包安装，替换光盘版 exe
- 音频库：`SMSound.dll`（304,640 字节，SHA-256 `7872547192ee74ccafdf394cd7e758cda88b6d6e43e224bce5f2f1e1907bc861`）
- CD3 音轨：原版 CD3 镜像（`.mds`/`.mdf`，含 23 首 CD-Audio 背景音乐）

## 主要功能

- **现代 Windows 10/11 原生兼容**：自研轻量级 16 位 RGB565 `ddraw.dll`（见 [src/gloria_ddraw/ddraw_wrapper.cpp](src/gloria_ddraw/ddraw_wrapper.cpp)），无需第三方 `cnc-ddraw`，支持自由拖拽缩放、最大化、`Alt+Enter` 无边框全屏及 4:3 等比鼠标坐标映射；画面经 Direct3D 11 着色器锐化放大（不支持时自动退回 GDI），游戏文字按窗口实际分辨率重绘为高清文字，并支持高 DPI 缩放；已修复切窗口/按 `Alt` 自动退出的原版逻辑，并跳过无法在现代系统解码的 1994 Indeo 3.2 开场 AVI。
- **免 CD + 本地 BGM**：通过透明代理 `version.dll`（见 [src/gloria_hook/version_proxy.cpp](src/gloria_hook/version_proxy.cpp)）绕过 CD2 检测与 Delphi `TMediaPlayer` 的 `No MCI device open` 异常，并将 `PlayBGM` 重定向至本地 `music\track02.wav`~`track24.wav` 循环播放。
- **操作改进**：属性/角色界面可用 `Esc` 返回；点击人物身体任意位置即可交互；键盘操作时自动隐藏指针。
- **画面设置（可选）**：在游戏目录新建 `gloria_video.ini`：

  ```ini
  [Video]
  Filter=sharp      ; sharp 锐化（默认）/ smooth 平滑 / pixel 清晰像素 / gdi 关闭 GPU
  Sharpness=50      ; 0~100，仅 sharp 有效
  HDText=1          ; 1 开启高清文字，0 关闭
  ```
- **免转区简体中文渲染**：关闭原版韩文专用点阵字库，Hook Win32 GDI 文本测量与绘制 API，按 96 DPI 归一化宋体字号并将 GBK/UI 词典直接转为 UTF-16 绘制；同时 Hook `SMSound.dll!mmioOpenA` 解决非韩文系统下韩文语音文件名加载问题。

## 从源码构建

前置依赖：Windows + PowerShell 7（`pwsh`）+ Visual Studio 2019/2022 任意版本（需“使用 C++ 的桌面开发”工作负载，脚本通过 `vswhere` 自动定位；也可用环境变量 `GLORIA_VCVARSALL` 指定 `vcvarsall.bat`）。以下命令均在仓库根目录执行：

```powershell
# 1. 编译自研 16 位 DirectDraw 兼容层与免 CD/中文 Hook DLL
pwsh -File src\gloria_ddraw\build.ps1
pwsh -File src\gloria_hook\build.ps1

# 2. （可选）从原版 CD3 镜像提取 23 首 BGM 到 build\music\
pwsh -File tools\extract_cd3_bgm.ps1

# 3. 校验 4.0.3 exe、合并译文、生成本地化图片与完整补丁包到 build\full_patch\
pwsh -File tools\build_full_patch.ps1
```

- 构建需要仓库根目录下的 `patch\`（4.0.3 补丁：`hergloria.exe`、`Gogma.dat`、`data\`、`history.txt`，不入库）。构建时把它覆盖到光盘原版数据上，再翻译、打包，4.0.3 新增与修改的脚本、图片、语音和 exe 会一起装进游戏。
- 对话头像：光盘里的 `FACEBMP.bmp` / `FACEBMP2.BMP` 是全黑占位图。把完整头像图放在仓库根目录或 `patch\data\`，构建时会打包进去（不入库）。

- 译文以仓库内 `locales/zh-CN/*.tsv` 为准，干净 clone 无需 `work/` 即可构建；本地 `work/translated` 存在时只做增量覆盖，并把合并结果写回 `locales`。
- 原版脚本与图片从 `Original Game Files\Gloria In Excelsis Deo CD2.mdf` 自动解出到 `work\orig_game\`（也可手动运行 `tools\extract_orig_game.ps1`），不再读取游戏目录里可能已被汉化污染的 `backup_orig_*`。
- `build\music` 存在时会一并打进 `build\full_patch\music\`（仅供本机安装，请勿分发版权音轨）。

发布：用 `pwsh -File tools\build_full_patch.ps1 -Release` 构建（不打包 CD3 音乐），把 `build\full_patch` 压缩后发布。补丁包含汉化脚本、图片、UI 词典、字体、两个 DLL、一体化安装器，以及 4.0.3 补丁的 exe/数据和头像图（这些来自游戏本身，发布前请自行确认分发许可）。

玩家安装（推荐）：以管理员身份运行 `GloriaSetup.exe`，分别选择 CD1、CD2、CD3（镜像 `.mds`/`.mdf`/`.iso`/`.cue`，或已插入/挂载的光驱盘符），安装器会从光盘安装游戏到 `C:\Program Files (x86)\hergloria`、提取 CD3 背景音乐并打上补丁，同时创建桌面快捷方式。补丁包旁边或 `Original Game Files` 里的镜像、已插入的光盘会自动识别。`GloriaSetup.exe` 由构建脚本用 Windows 自带的 .NET Framework 4.5+ `csc.exe` 编译（不需要 Visual Studio），补丁数据已嵌入 exe，可单独拷到任意位置运行。

已经装好游戏的玩家也可以继续用 `install_patch.bat`，BGM 用 `extract_bgm.bat` 从自己的 CD3 镜像提取。

安装：把 `build\full_patch` 整个文件夹拷给玩家，右键以管理员身份运行 `install_patch.bat`（自动查找游戏目录，也可把游戏目录拖到 bat 上；会校验 exe 版本，首次安装把原版 `.sm` 与被替换的图片备份到 `backup_orig_sm\`、`backup_orig_data\`）。卸载：以管理员身份运行 `uninstall_patch.bat`，还原全部原版脚本与图片。

运行日志：`%TEMP%\gloria_hook.log`（补丁是否生效、各 Hook 是否成功，排查问题先看这里）。

## 仓库目录与文档导航

- [TECHNICAL.md](TECHNICAL.md) — 引擎逆向分析、内存补丁地址/字节记录与已知限制
- [manifest/inputs.json](manifest/inputs.json) — 原版输入文件 SHA-256 清单
- [locales/zh-CN/glossary.md](locales/zh-CN/glossary.md) — 简体中文人物、地名与术语规范
- `src/gloria_ddraw/` — 自研 16 位 RGB565 DirectDraw 兼容层源码
- `src/gloria_hook/` — `version.dll` 免 CD、本地 BGM 与中文 GDI Hook 源码
- `tools/` — BGM 提取、CD1 语音文件名修复、全量脚本提取与补丁构建脚本

## 版权与边界说明

本仓库仅包含原创源码、工具脚本、技术文档与汉化文本数据，**不包含任何原版光盘镜像、可执行文件或版权音视频素材**。原版游戏资源版权归原作者（Byulbram Creature / 별바람 크리쳐）所有，请使用个人合法持有的原版安装文件配合本工具构建本地补丁。
