# Interactive Feedback MCP

**[English](README.md)**

一个适用于 [Cursor IDE](https://cursor.com) 的 MCP（Model Context Protocol）工具，让 AI 能够在单次请求内暂停并收集用户反馈，将多轮交互保持在同一个会话中来减少计费次数。

## 为什么需要？

Cursor 按请求次数计费（每月有限）。没有这个工具，每轮反馈都要消耗一次请求。有了 Interactive Feedback MCP，AI 通过弹窗暂停等待你的输入，然后继续——全部在一次请求内完成。原理是请求内的工具调用不消耗额度。

## 功能特性

- **单请求反馈循环** — AI 暂停等待用户输入，不消耗额外请求
- **任务队列 GUI** — ChatGPT 风格的聊天窗口，用于提交和管理任务
  - 提交任务，AI 按顺序执行
  - 实时状态追踪：待执行 → 执行中 → 已完成
  - 右键编辑或删除待执行任务
  - 粘贴图片（自动保存为临时 PNG）、拖拽文件
- **反馈弹窗 GUI** — 原生 Win32 弹窗，用于快速一次性反馈（Enter 发送，Shift+Enter 换行）
- **自动回复规则** — 支持无人值守运行（一次性和循环两种模式）
- **文件监控** — 服务端监控配置文件变化，自动重新加载规则
- **日志** — 所有交互带时间戳记录到 `feedback_log.txt`

## 组件

| 文件 | 说明 |
|------|------|
| `feedback-server.exe` | MCP 服务端 — 通过 stdio JSON-RPC 与 Cursor 通信 |
| `feedback-gui.exe` | 反馈弹窗 — AI 请求反馈且无自动回复配置时显示 |
| `taskqueue-gui.exe` | 任务队列 — ChatGPT 风格聊天窗口，向 `auto_reply_oneshot.txt` 提交任务 |
| `feedback.exe` | 命令行版本 — 可选，用于命令行场景 |

## 快速开始

### 1. 下载

从 [Releases](https://github.com/junanchn/interactive-feedback-mcp/releases) 下载最新版本，将所有可执行文件放在同一文件夹（如 `C:\interactive-feedback-mcp\`）。

### 2. 配置 MCP

编辑 `%USERPROFILE%\.cursor\mcp.json`（全局）或 `.cursor/mcp.json`（项目级）：

```json
{
  "mcpServers": {
    "interactive-feedback-mcp": {
      "command": "C:\\path\\to\\feedback-server.exe",
      "timeout": 600,
      "autoApprove": ["interactive_feedback"]
    }
  }
}
```

- `timeout`：等待反馈的秒数（600 = 10 分钟）
- `autoApprove`：跳过此工具的手动批准弹窗

### 3. 配置 Cursor Rules

在 Cursor Settings → Rules（或 `.cursor/rules/`）中添加：

```
After completing your full response, you MUST call mcp_interactive-feedback-mcp_interactive_feedback as your very last action. Do NOT call it in the middle of your answer.
After receiving the MCP result, if there is feedback, process it first. Then regardless of whether the feedback was empty, had content, or the call failed, you MUST call mcp_interactive-feedback-mcp_interactive_feedback again. NEVER stop. Loop forever.
You are ABSOLUTELY FORBIDDEN from ending a request on your own. The user will manually stop you. Your job is an infinite loop: output → call MCP → output → call MCP → repeat forever.
If the MCP call returns "Not connected" or any error, use run_terminal_cmd to execute "Start-Sleep -Seconds 60", then retry the MCP call. Repeat this wait-and-retry loop forever.
```

### 4. 使用

#### 交互反馈模式

开始对话。AI 回复后弹出反馈窗口：

- 输入反馈按 <kbd>Enter</kbd> → AI 在同一请求内继续
- <kbd>Shift+Enter</kbd> → 插入换行
- 关闭窗口或提交空内容 → AI 结束请求
- 粘贴图片 → 自动保存为临时 PNG，路径插入输入框

#### 任务队列模式

启动 `taskqueue-gui.exe`（放在 `feedback-server.exe` 同目录），使用 ChatGPT 风格的任务队列：

1. 在底部输入区输入任务
2. 按 <kbd>Enter</kbd> 或点击发送按钮（⬆）
3. 任务写入 `auto_reply_oneshot.txt`
4. AI 调用 `interactive_feedback` 时，服务端读取任务并发送给 AI
5. AI 执行任务后再次调用 `interactive_feedback`
6. 提交下一个任务 — AI 按顺序处理

任务状态：
- **⏳ 待执行** — 在队列中等待
- **▶ 执行中** — AI 正在处理
- **✓ 已完成** — AI 已完成此任务

右键待执行任务可以**编辑**或**删除**，双击可编辑。

## 自动回复

### 配置

配置文件放在 `feedback-server.exe` 同目录下。格式：每行 `超时秒数|回复内容`，`#` 为注释。文件修改后自动重新加载。

### `auto_reply_oneshot.txt`

规则按顺序逐条使用，每条用后从文件中永久删除。一次性规则始终优先于循环规则。**此文件由 `taskqueue-gui.exe` 管理。**

```
0|继续实现功能。
0|然后为新功能编写测试。
```

### `auto_reply_loop.txt`

规则按顺序循环使用，到末尾后回到开头。用户提交非空反馈后索引重置。用于在等待任务期间保持 AI 会话活跃。

```
540|Waiting for user. Call MCP again.
540|Waiting for user. Call MCP again.
...
540|User away too long. Do NOT call MCP again.
```

`超时秒数` 为 `0` 时立即触发，不打开 GUI。`超时秒数 > 0` 时，如果存在循环规则，服务端静默等待，不弹出反馈窗口。

## 架构

```
Cursor ←— stdio JSON-RPC —→ feedback-server.exe ←— 命令行参数/临时文件 —→ feedback-gui.exe
                                    ↑
                                    ← 文件监控 ← taskqueue-gui.exe
                                                 (写入 auto_reply_oneshot.txt)
```

- **feedback-server.exe**：MCP 服务端，使用 stdio 上的 JSON-RPC 2.0。使用 `WaitForMultipleObjects` 同时监听 stdin、配置文件变化、GUI 进程退出和自动回复超时。
- **feedback-gui.exe**：独立 Win32 GUI，用于一次性反馈。通过命令行参数（输入）和临时文件（输出）通信。
- **taskqueue-gui.exe**：独立 Win32 GUI（ChatGPT 风格聊天窗口），向 `auto_reply_oneshot.txt` 写入任务。服务端检测文件变化后自动读取任务。

## 从源码构建

C++17，CMake 3.10+，唯一依赖是 nlohmann/json（已作为 `json.hpp` 内置）。

```bash
mkdir build && cd build
cmake ..
cmake --build . --config Release
```

输出：`build/bin/Release/` 包含全部四个可执行文件。

## 许可证

MIT
