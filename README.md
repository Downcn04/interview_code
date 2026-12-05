# 会议 / 面试 AI 助手（共享屏幕不可见）

实时把麦克风或会议声音转成文字，交给大模型，在悬浮小窗显示回答。窗口使用 Windows
`SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`，在屏幕共享 / 录屏 / 截图中对观众不可见，
仅本机可见；支持拖动、半透明、最小化。

> 本项目**仅使用阿里云智能语音交互（实时语音识别）**，请先开通并配置阿里云，再运行。

> 详细的安装、配置、日常操作、音频设备、记忆与排障说明见 [docs/使用手册.md](docs/使用手册.md)。

## 功能

- 阿里云实时语音识别（WebSocket 流式，中文 / 英文）
- WASAPI Loopback 捕获会议声音 + 麦克风双流，面试官触发 AI，候选人只记录
- 静音保活、WebSocket 心跳、异常断线退避重连
- 大模型：任意 OpenAI 兼容接口（DeepSeek / OpenAI / Ollama / vLLM …）
- 中期记忆：token 预算 + 异步压缩旧对话，不阻塞回答
- 项目卡常驻索引 + front matter 关键词命中，命中后只注入相关小节
- 最近 episode 的 weak_points 自动回写下一次面试上下文
- Eval 看板含项目卡维护、TODO 清单（`eval/todos.json`）
- 面试化系统提示：独立 `system_prompt.txt`（支持多行），可按岗位方向作答
- 可选简历 / JD 注入：`resume.md`、`jd.md`（存在才加载）
- 悬浮窗：无边框、置顶、半透明、可拖动、可最小化成细条、共享不可见

## 技术栈

- C++17 + Qt6（Widgets / Multimedia / Network / WebSockets）
- 构建：CMake + Ninja + MinGW 13.1
- 共享不可见：Win32 `SetWindowDisplayAffinity`

## 目录结构

```
.
├── CMakeLists.txt
├── build.ps1             # 一键构建脚本
├── .env.example          # 配置模板（复制为 .env）
├── system_prompt.txt     # 面试化系统提示（存在则优先使用）
├── docs/使用手册.md       # 安装 / 使用 / 排障
├── eval/                 # 题库、rubric、judge、结果、报告、看板
├── memory/               # 项目卡、episode
├── sessions/             # 每次面试的 JSONL 事件日志
└── src/
    ├── main.cpp          # 入口与 CLI 自检 / 评测命令
    ├── config.h/.cpp     # 读取 .env / 环境变量 / 提示词文件
    ├── mainwindow.h/.cpp # 悬浮窗 UI、双流、共享不可见
    ├── asrbackend.h      # ASR 抽象接口
    ├── aliyunasr.h/.cpp  # 阿里云实时识别、心跳、重连
    ├── loopbackaudio.*   # WASAPI Loopback 采集与重采样
    ├── turnassembler.*   # 合句 / 防抖
    ├── aiclient.h/.cpp   # 大模型调用 + 上下文摘要
    ├── memorystore.*     # 项目卡按命中注入
    ├── sessionlogger.*   # 会话日志
    ├── episodearchiver.* # episode 归档
    └── evalrunner.*      # 评测、裁判、报告、看板
```

## 环境要求

- Qt 6.7.3（win64_mingw，需含 `qtmultimedia`、`qtwebsockets`）
- MinGW 13.1 工具链
- CMake + Ninja
- 阿里云智能语音交互账号（必须）
- Windows 10 1809（build 17763）或更高

## 阿里云准备（必须）

1. 控制台开通「智能语音交互 → 实时语音识别」
2. 创建项目，获取 **AppKey**
3. 创建 **AccessKey ID / Secret**
4. 以上必须属于同一个阿里云账号；程序会用 AccessKey 自动换取 Token

## 配置

复制 `.env.example` 为 `.env`，按文件内注释填写大模型与阿里云配置。

## 构建

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

产物：

- `build\MeetingAI.exe`：无控制台 GUI；
- `build\MeetingAI-cli.exe`：带控制台，自检 / 评测命令使用它。

## 运行

```powershell
$env:Path = "C:\Qt\6.7.3\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;" + $env:Path
.\build\MeetingAI.exe
```

自检（在项目根目录运行）：

```powershell
.\build\MeetingAI-cli.exe --test-token   # 验证 AccessKey 能否换取 Token
.\build\MeetingAI-cli.exe --test-asr     # 验证 AppKey 与实时识别服务是否可用
.\build\MeetingAI-cli.exe --list-audio   # 列出 Loopback 可选播放设备
.\build\MeetingAI-cli.exe --test-loopback 2
```

## 说明

- 远程面试推荐戴耳机：程序通过 WASAPI Loopback 捕获系统播放声音作为「面试官」一路；麦克风作为第二路，只记录不触发 AI。
- 未配置 `AI_API_KEY` 时以模拟模式运行，便于先验证界面与识别。
- `.env`、会话、模型、二进制均不入库，请本地准备，并注意音频与回答的隐私合规。
