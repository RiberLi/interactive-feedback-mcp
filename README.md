# Interactive Feedback MCP

**[中文版](README_zh.md)**

An MCP (Model Context Protocol) tool for [Cursor IDE](https://cursor.com) that lets the AI pause and wait for user feedback within a single request, reducing billing costs by keeping multi-turn interactions in one session.

## Why?

Cursor bills by request (limited monthly). Without this tool, each round of feedback costs a new request. With Interactive Feedback MCP, the AI pauses and waits for your input, then continues — all within one request. Tool calls within a request are free.

## Features

- **Single-request feedback loop** — AI pauses and waits for user input without consuming extra requests
- **Task Queue GUI** — ChatGPT-style chat window for submitting and managing tasks
  - Submit tasks that the AI executes sequentially
  - Real-time status tracking: pending → executing → completed
  - Right-click to edit or delete pending tasks
  - Paste images (auto-saved as temp PNG files) and drag & drop files
- **Feedback GUI** — native Win32 popup for quick one-off feedback (Enter to send, Shift+Enter for newline)
- **Auto-reply rules** for unattended operation (oneshot and loop modes)
- **File monitoring** — server watches config files for changes, auto-reloads rules
- **Logging** — all interactions timestamped in `feedback_log.txt`

## Components

| File | Description |
|------|-------------|
| `feedback-server.exe` | MCP server — communicates with Cursor via JSON-RPC over stdio |
| `feedback-gui.exe` | Feedback popup — shown when AI requests feedback and no auto-reply is configured |
| `taskqueue-gui.exe` | Task Queue — ChatGPT-style chat window for submitting tasks to `auto_reply_oneshot.txt` |
| `feedback.exe` | CLI version — optional, for command-line usage |

## Quick Start

### 1. Download

Download the latest release from [Releases](https://github.com/junanchn/interactive-feedback-mcp/releases). Place all executables in the same folder (e.g. `C:\interactive-feedback-mcp\`).

### 2. Configure MCP

Edit `%USERPROFILE%\.cursor\mcp.json` (global) or `.cursor/mcp.json` (project-level):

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

- `timeout`: seconds to wait for feedback (600 = 10 minutes)
- `autoApprove`: skip manual approval popup for this tool

### 3. Configure Cursor Rules

Add to Cursor Settings → Rules (or `.cursor/rules/`):

```
After completing your full response, you MUST call mcp_interactive-feedback-mcp_interactive_feedback as your very last action. Do NOT call it in the middle of your answer.
After receiving the MCP result, if there is feedback, process it first. Then regardless of whether the feedback was empty, had content, or the call failed, you MUST call mcp_interactive-feedback-mcp_interactive_feedback again. NEVER stop. Loop forever.
You are ABSOLUTELY FORBIDDEN from ending a request on your own. The user will manually stop you. Your job is an infinite loop: output → call MCP → output → call MCP → repeat forever.
If the MCP call returns "Not connected" or any error, use run_terminal_cmd to execute "Start-Sleep -Seconds 60", then retry the MCP call. Repeat this wait-and-retry loop forever.
```

### 4. Use

#### Interactive feedback mode

Start a chat. After the AI responds, a feedback window pops up:

- Type feedback and press <kbd>Enter</kbd> → AI continues in the same request
- <kbd>Shift+Enter</kbd> → insert newline
- Close the window or submit empty → AI ends the request
- Paste images → auto-saved as temp PNG, path inserted into input

#### Task Queue mode

Launch `taskqueue-gui.exe` (from the same folder as `feedback-server.exe`) to use the ChatGPT-style task queue:

1. Type a task in the input area at the bottom
2. Press <kbd>Enter</kbd> or click the send button (⬆)
3. The task is written to `auto_reply_oneshot.txt`
4. When the AI calls `interactive_feedback`, the server reads the task and sends it to the AI
5. The AI executes the task, then calls `interactive_feedback` again
6. Submit the next task — the AI processes them sequentially

Task statuses:
- **⏳ pending** — waiting in queue
- **▶ executing** — currently being processed by AI
- **✓ completed** — AI finished this task

Right-click a pending task to **Edit** or **Delete** it. Double-click to edit.

## Auto-Reply

### Setup

Place config files in the same folder as `feedback-server.exe`. Format: `timeout_seconds|reply_text` per line. `#` for comments. Files are auto-reloaded on change.

### `auto_reply_oneshot.txt`

Rules used once in order. After a rule fires, it is permanently deleted from the file. Oneshot rules always take priority over loop rules. **This file is managed by `taskqueue-gui.exe`.**

```
0|Continue with the implementation.
0|Now write tests for the new feature.
```

### `auto_reply_loop.txt`

Rules cycle in order, wrapping around after the last one. The cycle resets when a user submits non-empty feedback. Used to keep the AI session alive while waiting for tasks.

```
540|Waiting for user. Call MCP again.
540|Waiting for user. Call MCP again.
...
540|User away too long. Do NOT call MCP again.
```

When `timeout_seconds` is `0`, auto-reply fires immediately (no GUI). When `timeout_seconds > 0`, the server waits silently — no feedback popup is shown if loop rules exist with a timeout.

## Architecture

```
Cursor ←— stdio JSON-RPC —→ feedback-server.exe ←— args/temp file —→ feedback-gui.exe
                                    ↑
                                    ← file monitoring ← taskqueue-gui.exe
                                                        (writes auto_reply_oneshot.txt)
```

- **feedback-server.exe**: MCP server using JSON-RPC 2.0 over stdio. Uses `WaitForMultipleObjects` to simultaneously monitor stdin, config file changes, GUI process exit, and auto-reply timeouts.
- **feedback-gui.exe**: Standalone Win32 GUI for one-off feedback. Communicates via command-line args (input) and temp files (output).
- **taskqueue-gui.exe**: Standalone Win32 GUI (ChatGPT-style chat window) that writes tasks to `auto_reply_oneshot.txt`. The server detects file changes and reads tasks automatically.

## Build from Source

C++17, CMake 3.10+. Only dependency is nlohmann/json (bundled as `json.hpp`).

```bash
mkdir build && cd build
cmake ..
cmake --build . --config Release
```

Output: `build/bin/Release/` contains all four executables.

## License

MIT
