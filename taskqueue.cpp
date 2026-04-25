// Task Queue GUI - Multi-session chat window
// Left panel: session list  |  Right panel: chat messages
// Enter=send  Shift+Enter=newline  Ctrl+V=paste image  Drag=file
// Right-click chat bubble to copy text
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>
#include "common.h"
#include <ctime>
#include <map>
#include <algorithm>

#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER 0x1501
#endif

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")

// ============================================================
// Colors
// ============================================================

static const COLORREF CLR_BG        = RGB(255, 255, 255);
static const COLORREF CLR_MSG_BG    = RGB(244, 244, 245);
static const COLORREF CLR_TEXT      = RGB(13, 13, 13);
static const COLORREF CLR_TEXT_SEC  = RGB(142, 142, 147);
static const COLORREF CLR_ACCENT    = RGB(16, 163, 127);
static const COLORREF CLR_SEND_BG   = RGB(0, 0, 0);
static const COLORREF CLR_SEND_HOV  = RGB(64, 64, 64);
static const COLORREF CLR_INPUT_BDR = RGB(217, 217, 227);
static const COLORREF CLR_INPUT_FOC = RGB(16, 163, 127);
static const COLORREF CLR_BAR_BG   = RGB(255, 255, 255);
static const COLORREF CLR_BAR_TOP  = RGB(232, 232, 232);
static const COLORREF CLR_SEL      = RGB(236, 243, 254);
static const COLORREF CLR_TAG_PEND = RGB(245, 158, 11);
static const COLORREF CLR_TAG_EXEC = RGB(59, 130, 246);
static const COLORREF CLR_TAG_DONE = RGB(16, 163, 127);
static const COLORREF CLR_TAG_DEL  = RGB(220, 38, 38);
static const COLORREF CLR_AI_BG    = RGB(255, 255, 255);
static const COLORREF CLR_AI_BDR   = RGB(16, 163, 127);
static const COLORREF CLR_USR_BG   = RGB(244, 244, 245);
static const COLORREF CLR_SIDEBAR  = RGB(247, 247, 248);
static const COLORREF CLR_SB_SEL   = RGB(232, 243, 255);
static const COLORREF CLR_SB_HOV   = RGB(240, 240, 242);
static const COLORREF CLR_SB_BDR   = RGB(232, 232, 232);
static const COLORREF CLR_UNREAD   = RGB(239, 68, 68);

// ============================================================
// Data types
// ============================================================

enum class Status { PENDING, EXECUTING, SENT, EDITED, DELETED };
enum class Role   { USER, ASSISTANT };

struct ChatItem {
    std::wstring text;
    std::wstring time_str;
    Status       status;
    Role         role = Role::USER;
};

struct SessionData {
    SessionInfo           info;
    std::vector<ChatItem> chat;
    std::streamoff        log_offset = 0;
    int                   unread = 0;
    bool                  alive = true;
    int                   idle_polls = 0;
};

struct Command {
    std::wstring name;
    std::string prefix;
};

// ============================================================
// Globals
// ============================================================

struct App {
    fs::path exe_dir;
    HWND  hwnd        = nullptr;
    HWND  hwnd_sess   = nullptr;   // session list (left panel)
    HWND  hwnd_list   = nullptr;   // chat list (right panel)
    HWND  hwnd_edit   = nullptr;
    HWND  hwnd_send   = nullptr;
    HFONT font        = nullptr;
    HFONT font_sm     = nullptr;
    HFONT font_bd     = nullptr;
    HFONT font_tag    = nullptr;
    HBRUSH br_bg      = nullptr;
    HBRUSH br_msg     = nullptr;
    HBRUSH br_ai      = nullptr;
    HBRUSH br_bar     = nullptr;
    HBRUSH br_sidebar = nullptr;
    bool send_hover   = false;
    bool send_press   = false;
    bool edit_focus   = false;
    RECT input_frame  = {};
    int sidebar_w     = 0;
};

static App app;
static std::vector<SessionData> g_sessions;
static int g_sel_session = -1;
static WNDPROC   g_orig_edit = nullptr;
static WNDPROC   g_orig_send = nullptr;
static WNDPROC   g_orig_sess = nullptr;
static ULONG_PTR g_gdip      = 0;

static std::vector<Command> g_commands;
static int g_active_cmd = -1;
static fs::file_time_type g_cmd_file_time = {};
static HWND g_hwnd_overlay = nullptr;
static int g_overlay_idx = -1;
static bool g_overlay_is_ai = false;
static HBRUSH g_br_usr = nullptr;
static WNDPROC g_orig_list = nullptr;
static WNDPROC g_orig_overlay = nullptr;
static RECT g_cmd_bar_rect = {};
static std::vector<RECT> g_cmd_chip_rects;

static std::vector<std::wstring> g_quick_replies;
static fs::file_time_type g_qr_file_time = {};
static std::vector<RECT> g_qr_chip_rects;
static RECT g_qr_bar_rect = {};

static HWND g_hwnd_search = nullptr;
static bool g_search_visible = false;
static WNDPROC g_orig_search = nullptr;

static std::map<std::wstring, Gdiplus::Image*> g_img_cache;

struct TaskItem {
    int id = 0;
    std::wstring text;
    std::string status;  // "pending", "running", "done"
    DWORD session_pid = 0;
};
static std::vector<TaskItem> g_shared_tasks;
static fs::file_time_type g_task_file_time = {};
static int g_next_task_id = 1;

static std::vector<std::wstring> g_input_history;
static int g_history_pos = -1;
static std::wstring g_history_draft;

static const UINT_PTR IDC_SESS = 100;
static const UINT_PTR IDC_LIST = 101;
static const UINT_PTR IDC_EDIT = 102;
static const UINT_PTR IDC_SEND = 103;
static const UINT_PTR IDC_SEARCH = 104;
static const UINT_PTR IDT_POLL = 201;
static const UINT_PTR IDM_SET_PROMPT = 5001;
static const UINT_PTR IDM_SET_COMMANDS = 5002;
static const UINT_PTR IDM_SET_QR = 5003;
static const UINT_PTR IDM_SET_TASKS = 5004;

static std::string load_prompt_prefix() {
    fs::path pp = app.exe_dir / "prompt_prefix.txt";
    if (!fs::exists(pp)) return "";
    std::ifstream f(pp, std::ios::binary);
    if (!f) return "";
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

static void open_prompt_editor() {
    fs::path pp = app.exe_dir / "prompt_prefix.txt";
    if (!fs::exists(pp)) {
        std::ofstream f(pp, std::ios::binary);
        if (f) f << "";
    }
    ShellExecuteW(nullptr, L"open", L"notepad.exe", pp.wstring().c_str(), nullptr, SW_SHOW);
}

static void load_commands() {
    fs::path p = app.exe_dir / "commands.json";
    if (!fs::exists(p)) {
        nlohmann::json j = nlohmann::json::array();
        j.push_back({{"name", "kworkflow"}, {"prefix", "/kworkflow"}});
        j.push_back({{"name", "qa"}, {"prefix", "/qa"}});
        j.push_back({{"name", "cr"}, {"prefix", "/cr"}});
        j.push_back({{"name", "analysis"}, {"prefix", "/analysis"}});
        std::ofstream out(p);
        if (out) out << j.dump(2);
    }
    g_commands.clear();
    g_active_cmd = -1;
    std::error_code ec;
    g_cmd_file_time = fs::last_write_time(p, ec);
    std::ifstream f(p, std::ios::binary);
    if (!f) return;
    try {
        auto j = nlohmann::json::parse(f);
        for (auto& item : j) {
            Command cmd;
            cmd.name = utf8_to_wide(item.value("name", ""));
            cmd.prefix = item.value("prefix", "");
            if (!cmd.name.empty() && !cmd.prefix.empty())
                g_commands.push_back(std::move(cmd));
        }
    } catch (...) {}
}

static void do_layout(int cw, int ch);
static void reload_commands_if_changed() {
    fs::path p = app.exe_dir / "commands.json";
    if (!fs::exists(p)) return;
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    if (ec || t == g_cmd_file_time) return;
    load_commands();
    RECT rc; GetClientRect(app.hwnd, &rc);
    do_layout(rc.right, rc.bottom);
}

static void open_commands_editor() {
    fs::path p = app.exe_dir / "commands.json";
    if (!fs::exists(p)) {
        nlohmann::json j = nlohmann::json::array();
        j.push_back({{"name", "kworkflow"}, {"prefix", "/kworkflow"}});
        std::ofstream out(p);
        if (out) out << j.dump(2);
    }
    ShellExecuteW(nullptr, L"open", L"notepad.exe", p.wstring().c_str(), nullptr, SW_SHOW);
}

static void load_quick_replies() {
    fs::path p = app.exe_dir / "quick_replies.json";
    if (!fs::exists(p)) {
        nlohmann::json j = nlohmann::json::array();
        for (auto& s : {"\xe7\xbb\xa7\xe7\xbb\xad", "\xe7\xa1\xae\xe8\xae\xa4", "\xe5\x8f\x96\xe6\xb6\x88", "\xe9\x87\x8d\xe8\xaf\x95", "\xe8\xb7\xb3\xe8\xbf\x87"})
            j.push_back(s);
        std::ofstream out(p);
        if (out) out << j.dump(2);
    }
    g_quick_replies.clear();
    std::error_code ec;
    g_qr_file_time = fs::last_write_time(p, ec);
    std::ifstream f(p, std::ios::binary);
    if (!f) return;
    try {
        auto j = nlohmann::json::parse(f);
        for (auto& item : j) {
            if (item.is_string()) {
                std::wstring w = utf8_to_wide(item.get<std::string>());
                if (!w.empty()) g_quick_replies.push_back(std::move(w));
            }
        }
    } catch (...) {}
}

static void reload_qr_if_changed() {
    fs::path p = app.exe_dir / "quick_replies.json";
    if (!fs::exists(p)) return;
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    if (ec || t == g_qr_file_time) return;
    load_quick_replies();
    RECT rc; GetClientRect(app.hwnd, &rc);
    do_layout(rc.right, rc.bottom);
}

static void open_qr_editor() {
    fs::path p = app.exe_dir / "quick_replies.json";
    if (!fs::exists(p)) {
        nlohmann::json j = nlohmann::json::array();
        j.push_back("\xe7\xbb\xa7\xe7\xbb\xad");
        std::ofstream out(p);
        if (out) out << j.dump(2);
    }
    ShellExecuteW(nullptr, L"open", L"notepad.exe", p.wstring().c_str(), nullptr, SW_SHOW);
}

static void open_tasks_editor() {
    fs::path p = app.exe_dir / "task.txt";
    if (!fs::exists(p)) {
        std::ofstream out(p);
    }
    ShellExecuteW(nullptr, L"open", L"notepad.exe", p.wstring().c_str(), nullptr, SW_SHOW);
}

static std::wstring extract_image_path(const std::wstring& text) {
    std::wstring t = text;
    while (!t.empty() && (t.front() == L' ' || t.front() == L'\t')) t.erase(t.begin());
    while (!t.empty() && (t.back() == L' ' || t.back() == L'\t' || t.back() == L'\r' || t.back() == L'\n')) t.pop_back();
    if (t.size() < 5) return {};
    std::wstring lower = t;
    for (auto& c : lower) c = towlower(c);
    auto endsWith = [](const std::wstring& s, const wchar_t* suffix) {
        size_t sl = wcslen(suffix);
        return s.size() >= sl && s.compare(s.size() - sl, sl, suffix) == 0;
    };
    if (endsWith(lower, L".png") || endsWith(lower, L".jpg") || endsWith(lower, L".jpeg") ||
        endsWith(lower, L".gif") || endsWith(lower, L".bmp")) {
        if (fs::exists(t)) return t;
    }
    return {};
}

static Gdiplus::Image* get_cached_image(const std::wstring& path) {
    auto it = g_img_cache.find(path);
    if (it != g_img_cache.end()) return it->second;
    auto* img = Gdiplus::Image::FromFile(path.c_str());
    if (!img || img->GetLastStatus() != Gdiplus::Ok) {
        delete img;
        g_img_cache[path] = nullptr;
        return nullptr;
    }
    g_img_cache[path] = img;
    return img;
}

static void load_shared_tasks() {
    fs::path p = app.exe_dir / "task.txt";
    g_shared_tasks.clear();
    if (!fs::exists(p)) return;
    std::error_code ec;
    g_task_file_time = fs::last_write_time(p, ec);
    std::ifstream f(p);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty()) continue;
        TaskItem t;
        t.id = g_next_task_id++;
        if (line.rfind("[done] ", 0) == 0) {
            t.status = "done";
            line = line.substr(7);
        } else if (line.rfind("[running] ", 0) == 0) {
            t.status = "running";
            line = line.substr(10);
        } else {
            t.status = "pending";
        }
        t.text = utf8_to_wide(line);
        if (!t.text.empty()) g_shared_tasks.push_back(std::move(t));
    }
}

static void save_shared_tasks() {
    fs::path p = app.exe_dir / "task.txt";
    std::ofstream out(p, std::ios::trunc);
    if (!out) return;
    for (auto& t : g_shared_tasks) {
        if (t.status == "done")
            out << "[done] ";
        else if (t.status == "running")
            out << "[running] ";
        out << wide_to_utf8(t.text) << "\n";
    }
    std::error_code ec;
    g_task_file_time = fs::last_write_time(p, ec);
}

static void reload_tasks_if_changed() {
    fs::path p = app.exe_dir / "task.txt";
    if (!fs::exists(p)) return;
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    if (ec || t == g_task_file_time) return;
    load_shared_tasks();
}

static const UINT IDM_EDIT   = 301;
static const UINT IDM_DELETE = 302;
static const UINT IDM_COPY   = 303;

// ============================================================
// Helpers
// ============================================================

static int dpi_scale(int v) {
    static int d = 0;
    if (!d) { HDC h = GetDC(nullptr); d = GetDeviceCaps(h, LOGPIXELSY); ReleaseDC(nullptr, h); }
    return MulDiv(v, d, 96);
}

static void insert_files(HDROP hd, HWND t) {
    UINT c = DragQueryFileW(hd, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < c; ++i) {
        UINT l = DragQueryFileW(hd, i, nullptr, 0);
        std::wstring p(l, L'\0'); DragQueryFileW(hd, i, &p[0], l + 1);
        if (i) SendMessageW(t, EM_REPLACESEL, TRUE, (LPARAM)L"\r\n");
        SendMessageW(t, EM_REPLACESEL, TRUE, (LPARAM)p.c_str());
    }
}

static bool png_clsid(CLSID* c) {
    UINT n = 0, s = 0; Gdiplus::GetImageEncodersSize(&n, &s); if (!s) return false;
    std::vector<BYTE> b(s);
    auto* ci = reinterpret_cast<Gdiplus::ImageCodecInfo*>(b.data());
    Gdiplus::GetImageEncoders(n, s, ci);
    for (UINT i = 0; i < n; i++) if (!wcscmp(ci[i].MimeType, L"image/png")) { *c = ci[i].Clsid; return true; }
    return false;
}

static std::wstring save_clip_img(HWND o) {
    if (!OpenClipboard(o)) return {};
    HBITMAP h = (HBITMAP)GetClipboardData(CF_BITMAP);
    if (!h) { CloseClipboard(); return {}; }
    Gdiplus::Bitmap bm(h, nullptr); CloseClipboard();
    if (bm.GetLastStatus() != Gdiplus::Ok) return {};
    CLSID enc; if (!png_clsid(&enc)) return {};
    WCHAR td[MAX_PATH]; GetTempPathW(MAX_PATH, td);
    static LONG seq = 0;
    std::wstring p = std::wstring(td) + L"feedback_img_"
        + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(InterlockedIncrement(&seq)) + L".png";
    if (bm.Save(p.c_str(), &enc, nullptr) != Gdiplus::Ok) return {};
    return p;
}

static std::wstring now_str() {
    time_t t = time(nullptr); struct tm m; localtime_s(&m, &t);
    wchar_t b[32]; swprintf_s(b, L"%02d:%02d", m.tm_hour, m.tm_min); return b;
}

static std::string flatten(const std::string& s) {
    std::string o; o.reserve(s.size());
    for (char c : s) { if (c == '\r') continue; o += (c == '\n') ? ' ' : c; }
    return o;
}

static SessionData* cur_session() {
    if (g_sel_session >= 0 && g_sel_session < (int)g_sessions.size())
        return &g_sessions[g_sel_session];
    return nullptr;
}

// ============================================================
// Session file operations (per-session mutex/event/file)
// ============================================================

struct SessLock {
    HANDLE h = nullptr; bool ok = false;
    SessLock(const std::wstring& name) {
        h = CreateMutexW(nullptr, FALSE, name.c_str());
        if (h) { DWORD w = WaitForSingleObject(h, 5000); ok = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED); }
    }
    ~SessLock() { if (ok) ReleaseMutex(h); if (h) CloseHandle(h); }
    explicit operator bool() const { return ok; }
};

static bool write_rules(const fs::path& path, const std::vector<AutoReplyRule>& rules) {
    std::ofstream out(path, std::ios::trunc | std::ios::binary);
    if (!out) return false;
    for (size_t i = 0; i < rules.size(); i++) {
        out << rules[i].timeout_seconds << '|' << rules[i].text;
        if (i + 1 < rules.size()) out << '\n';
    }
    return out.good();
}

static void signal_session_event(const SessionInfo& si) {
    std::wstring name = utf8_to_wide(si.event_name);
    HANDLE evt = OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str());
    if (evt) { SetEvent(evt); CloseHandle(evt); }
}

static bool append_task_to_session(const SessionData& sd, const std::string& task) {
    std::wstring mx_name = utf8_to_wide(sd.info.mutex_name);
    SessLock lock(mx_name);
    if (!lock) return false;
    fs::path path = app.exe_dir / sd.info.oneshot_file;
    bool nl = false;
    { std::ifstream ck(path, std::ios::binary | std::ios::ate);
      if (ck && ck.tellg() > 0) { ck.seekg(-1, std::ios::end); char c; ck.get(c); nl = (c != '\n' && c != '\r'); } }
    std::ofstream out(path, std::ios::app | std::ios::binary);
    if (!out) return false;
    if (nl) out << '\n';
    out << "0|" << task << '\n';
    out.close();
    signal_session_event(sd.info);
    return true;
}

static bool remove_at_session(const SessionData& sd, int idx) {
    std::wstring mx_name = utf8_to_wide(sd.info.mutex_name);
    SessLock lock(mx_name);
    if (!lock) return false;
    fs::path path = app.exe_dir / sd.info.oneshot_file;
    auto rules = auto_reply_load(path);
    if (idx < 0 || idx >= (int)rules.size()) return false;
    rules.erase(rules.begin() + idx);
    return write_rules(path, rules);
}

// ============================================================
// Session/chat data management
// ============================================================

static int pending_count(const SessionData& sd) {
    int c = 0;
    for (auto& i : sd.chat)
        if (i.status == Status::PENDING || i.status == Status::EXECUTING) c++;
    return c;
}

static void refresh_statuses(SessionData& sd) {
    fs::path path = app.exe_dir / sd.info.oneshot_file;
    int file_n = (int)auto_reply_load(path).size();
    int chat_p = pending_count(sd);
    int consumed = chat_p - file_n;

    if (consumed > 0) {
        for (auto& it : sd.chat) {
            if (consumed <= 0) break;
            if (it.status == Status::PENDING || it.status == Status::EXECUTING) {
                it.status = Status::SENT;
                consumed--;
            }
        }
    }

    bool found_exec = false;
    for (auto& it : sd.chat) {
        if (it.status == Status::PENDING) {
            if (!found_exec) { it.status = Status::EXECUTING; found_exec = true; }
        }
    }
}

static std::wstring parse_time_from_log(const std::string& line) {
    auto p1 = line.find(' ');
    if (p1 == std::string::npos) return now_str();
    auto p2 = line.find(']', p1);
    if (p2 == std::string::npos) return now_str();
    std::string ts = line.substr(p1 + 1, p2 - p1 - 1);
    if (ts.size() >= 5)
        return utf8_to_wide(ts.substr(0, 5));
    return now_str();
}

static std::string extract_log_content(const std::string& line) {
    size_t p = line.find("] [");
    if (p == std::string::npos) return "";
    p = line.find("] ", p + 2);
    if (p == std::string::npos) return "";
    return line.substr(p + 2);
}

static bool load_new_ai_replies(SessionData& sd) {
    fs::path lp = app.exe_dir / sd.info.log_file;
    if (!fs::exists(lp)) return false;
    std::ifstream in(lp, std::ios::binary);
    if (!in) return false;

    in.seekg(0, std::ios::end);
    std::streamoff end = in.tellg();
    if (end <= sd.log_offset) return false;

    in.seekg(sd.log_offset);
    bool added = false;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        if (line.find("[AI_REQUEST]") != std::string::npos) {
            std::string content = extract_log_content(line);
            if (content.empty()) continue;
            if (content.find("worker ready") != std::string::npos) continue;
            if (content.find("Awaiting") != std::string::npos) continue;
            if (content.find("Requesting next task") != std::string::npos) continue;
            if (content.find("retry") != std::string::npos || content.find("Retry") != std::string::npos) continue;
            if (content.find("Next task requested") != std::string::npos) continue;
            if (content.find("timed out") != std::string::npos) continue;

            std::wstring wtext = utf8_to_wide(content);
            sd.chat.push_back({ wtext, parse_time_from_log(line), Status::SENT, Role::ASSISTANT });
            added = true;
        }
    }
    sd.log_offset = end;
    return added;
}

static int file_idx_for(const SessionData& sd, int chat_idx) {
    int fi = 0;
    for (int i = 0; i < chat_idx; i++)
        if (sd.chat[i].status == Status::PENDING || sd.chat[i].status == Status::EXECUTING) fi++;
    return fi;
}

static void reload_sessions() {
    session_cleanup_dead(app.exe_dir);
    auto infos = session_registry_load(app.exe_dir);

    for (auto& si : infos) {
        bool found = false;
        for (auto& sd : g_sessions) {
            if (sd.info.pid == si.pid) {
                sd.info = si;
                sd.alive = true;
                found = true;
                break;
            }
        }
        if (!found) {
            SessionData sd;
            sd.info = si;

            fs::path lp = app.exe_dir / si.log_file;
            if (fs::exists(lp)) {
                std::ifstream probe(lp, std::ios::binary | std::ios::ate);
                if (probe) sd.log_offset = probe.tellg();
            }
            g_sessions.push_back(std::move(sd));
        }
    }

    for (auto& sd : g_sessions) {
        bool still_alive = false;
        for (auto& si : infos)
            if (si.pid == sd.info.pid) { still_alive = true; break; }
        sd.alive = still_alive;
    }

    g_sessions.erase(std::remove_if(g_sessions.begin(), g_sessions.end(),
        [](const SessionData& sd) { return !sd.alive; }), g_sessions.end());
}

// ============================================================
// Drawing helpers
// ============================================================

static void draw_rounded_rect(HDC hdc, RECT r, int radius, COLORREF fill, COLORREF border, int pen_w = 1) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Color fc(GetRValue(fill), GetGValue(fill), GetBValue(fill));
    Gdiplus::Color bc(GetRValue(border), GetGValue(border), GetBValue(border));
    float x = (float)r.left, y = (float)r.top;
    float w = (float)(r.right - r.left), h = (float)(r.bottom - r.top);
    float d = (float)radius * 2.0f;

    Gdiplus::GraphicsPath path;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();

    Gdiplus::SolidBrush fb(fc);
    g.FillPath(&fb, &path);
    Gdiplus::Pen pn(bc, (Gdiplus::REAL)pen_w);
    g.DrawPath(&pn, &path);
}

static void draw_status_tag(HDC hdc, int x, int y, const wchar_t* text, COLORREF bg, COLORREF fg) {
    SelectObject(hdc, app.font_tag);
    SIZE sz; GetTextExtentPoint32W(hdc, text, (int)wcslen(text), &sz);
    int px = dpi_scale(8), py = dpi_scale(3);
    RECT tag = { x, y, x + sz.cx + px * 2, y + sz.cy + py * 2 };
    int r = dpi_scale(8);
    draw_rounded_rect(hdc, tag, r, bg, bg, 0);
    SetTextColor(hdc, fg);
    RECT tr = { tag.left + px, tag.top + py, tag.right - px, tag.bottom - py };
    DrawTextW(hdc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// ============================================================
// Chat list painting
// ============================================================

static int item_height(int idx, int w) {
    auto* sd = cur_session();
    if (!sd || idx < 0 || idx >= (int)sd->chat.size()) return dpi_scale(50);
    auto& item = sd->chat[idx];
    int px = dpi_scale(16);
    int max_bw = (int)(w * 0.75);
    int tw = max_bw - px * 2;
    if (tw < dpi_scale(60)) tw = dpi_scale(60);

    int img_h = 0;
    std::wstring img_path = extract_image_path(item.text);
    if (!img_path.empty()) {
        auto* img = get_cached_image(img_path);
        if (img) {
            int iw = img->GetWidth(), ih = img->GetHeight();
            int max_w = tw, max_h = dpi_scale(200);
            if (iw > max_w) { ih = ih * max_w / iw; iw = max_w; }
            if (ih > max_h) { iw = iw * max_h / ih; ih = max_h; }
            img_h = ih + dpi_scale(4);
        }
    }

    HDC hdc = GetDC(app.hwnd_list);
    SelectObject(hdc, app.font);
    RECT rc = {0, 0, tw, 0};
    if (img_path.empty())
        DrawTextW(hdc, item.text.c_str(), -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL);
    ReleaseDC(app.hwnd_list, hdc);

    int tag_h = dpi_scale(22);
    return rc.bottom + img_h + px * 2 + tag_h + dpi_scale(12);
}

static void paint_chat_item(DRAWITEMSTRUCT* dis) {
    auto* sd = cur_session();
    if (!sd || dis->itemID >= (UINT)sd->chat.size()) return;
    auto& item = sd->chat[dis->itemID];
    bool sel = (dis->itemState & ODS_SELECTED) != 0;
    bool is_ai = (item.role == Role::ASSISTANT);

    COLORREF row_bg = sel ? CLR_SEL : CLR_BG;
    HBRUSH bbr = CreateSolidBrush(row_bg);
    FillRect(dis->hDC, &dis->rcItem, bbr);
    DeleteObject(bbr);

    int px = dpi_scale(16);
    int py = dpi_scale(12);
    int r  = dpi_scale(16);
    int item_w = dis->rcItem.right - dis->rcItem.left;
    int max_bw = (int)(item_w * 0.75);

    HDC hdc = dis->hDC;
    SelectObject(hdc, app.font);
    int tw = max_bw - px * 2;
    if (tw < dpi_scale(60)) tw = dpi_scale(60);
    RECT mrc = {0, 0, tw, 0};
    DrawTextW(hdc, item.text.c_str(), -1, &mrc, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL);
    int text_h = mrc.bottom;
    int text_w = mrc.right;

    int bubble_w = text_w + px * 2;
    if (bubble_w > max_bw) bubble_w = max_bw;
    int min_w = dpi_scale(120);
    if (bubble_w < min_w) bubble_w = min_w;

    int tag_h = dpi_scale(22);
    int bubble_h = text_h + py * 2 + tag_h;

    RECT bubble;
    if (is_ai) {
        int ml = dpi_scale(16);
        bubble = { dis->rcItem.left + ml, dis->rcItem.top + dpi_scale(6),
                   dis->rcItem.left + ml + bubble_w, dis->rcItem.top + dpi_scale(6) + bubble_h };
    } else {
        int mr = dpi_scale(16);
        bubble = { dis->rcItem.right - mr - bubble_w, dis->rcItem.top + dpi_scale(6),
                   dis->rcItem.right - mr, dis->rcItem.top + dpi_scale(6) + bubble_h };
    }

    COLORREF bub_fill = is_ai ? CLR_AI_BG : CLR_USR_BG;
    COLORREF bub_bdr  = is_ai ? CLR_AI_BDR : CLR_USR_BG;
    draw_rounded_rect(hdc, bubble, r, bub_fill, bub_bdr, is_ai ? 2 : 0);

    SetBkMode(hdc, TRANSPARENT);

    RECT text_rc = { bubble.left + px, bubble.top + py,
                     bubble.right - px, bubble.bottom - py - tag_h };

    std::wstring img_path = extract_image_path(item.text);
    if (!img_path.empty()) {
        auto* img = get_cached_image(img_path);
        if (img) {
            int iw = img->GetWidth(), ih = img->GetHeight();
            int max_w = text_rc.right - text_rc.left, max_h = dpi_scale(200);
            if (iw > max_w) { ih = ih * max_w / iw; iw = max_w; }
            if (ih > max_h) { iw = iw * max_h / ih; ih = max_h; }
            Gdiplus::Graphics g(hdc);
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.DrawImage(img, (INT)text_rc.left, (INT)text_rc.top, iw, ih);
        }
    } else {
        SetTextColor(hdc, CLR_TEXT);
        SelectObject(hdc, app.font);
        DrawTextW(hdc, item.text.c_str(), -1, &text_rc, DT_WORDBREAK | DT_EDITCONTROL);
    }

    int tag_y = bubble.bottom - py - dpi_scale(16);

    SelectObject(hdc, app.font_sm);
    SetTextColor(hdc, CLR_TEXT_SEC);
    RECT time_rc = { bubble.left + px, tag_y, bubble.left + px + dpi_scale(60), bubble.bottom - py + dpi_scale(4) };
    DrawTextW(hdc, item.time_str.c_str(), -1, &time_rc, DT_SINGLELINE | DT_VCENTER);

    if (is_ai) {
        draw_status_tag(hdc, bubble.right - px - dpi_scale(36), tag_y,
                        L"\u2728 AI", CLR_ACCENT, RGB(255, 255, 255));
    } else {
        const wchar_t* tag_text = L"";
        COLORREF tag_bg = 0, tag_fg = RGB(255,255,255);
        switch (item.status) {
            case Status::PENDING:   tag_text = L"\u23F3 pending";    tag_bg = CLR_TAG_PEND; break;
            case Status::EXECUTING: tag_text = L"\u25B6 executing";  tag_bg = CLR_TAG_EXEC; break;
            case Status::SENT:      tag_text = L"\u2713 completed";  tag_bg = CLR_TAG_DONE; break;
            case Status::EDITED:    tag_text = L"\u270E edited";     tag_bg = CLR_TAG_PEND; break;
            case Status::DELETED:   tag_text = L"\u2717 deleted";    tag_bg = CLR_TAG_DEL;  break;
        }
        SIZE tsz; GetTextExtentPoint32W(hdc, tag_text, (int)wcslen(tag_text), &tsz);
        int tag_x = bubble.right - px - tsz.cx - dpi_scale(16);
        draw_status_tag(hdc, tag_x, tag_y, tag_text, tag_bg, tag_fg);
    }
}

// ============================================================
// Session list painting
// ============================================================

static void paint_session_item(DRAWITEMSTRUCT* dis) {
    if (dis->itemID >= (UINT)g_sessions.size()) return;
    auto& sd = g_sessions[dis->itemID];
    bool sel = ((int)dis->itemID == g_sel_session);
    HDC hdc = dis->hDC;

    COLORREF bg = sel ? CLR_SB_SEL : CLR_SIDEBAR;
    HBRUSH bbr = CreateSolidBrush(bg);
    FillRect(hdc, &dis->rcItem, bbr);
    DeleteObject(bbr);

    SetBkMode(hdc, TRANSPARENT);

    int px = dpi_scale(12);
    int py = dpi_scale(8);

    std::wstring name = utf8_to_wide(sd.info.name);
    if (name.size() > 20) name = name.substr(0, 18) + L"..";

    SelectObject(hdc, sel ? app.font_bd : app.font);
    SetTextColor(hdc, sd.alive ? CLR_TEXT : CLR_TEXT_SEC);
    RECT nr = { dis->rcItem.left + px, dis->rcItem.top + py,
                dis->rcItem.right - px - dpi_scale(24), dis->rcItem.top + py + dpi_scale(20) };
    DrawTextW(hdc, name.c_str(), -1, &nr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    std::wstring pid_str = L"PID " + std::to_wstring(sd.info.pid);
    if (!sd.alive) pid_str += L" (offline)";
    SelectObject(hdc, app.font_sm);
    SetTextColor(hdc, CLR_TEXT_SEC);
    RECT pr = { dis->rcItem.left + px, nr.bottom,
                dis->rcItem.right - px, nr.bottom + dpi_scale(16) };
    DrawTextW(hdc, pid_str.c_str(), -1, &pr, DT_SINGLELINE | DT_VCENTER);

    if (sd.unread > 0 && !sel) {
        int dot_r = dpi_scale(9);
        int dx = dis->rcItem.right - px - dot_r;
        int dy = dis->rcItem.top + (dis->rcItem.bottom - dis->rcItem.top) / 2 - dot_r / 2;
        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::SolidBrush rb(Gdiplus::Color(GetRValue(CLR_UNREAD), GetGValue(CLR_UNREAD), GetBValue(CLR_UNREAD)));
        g.FillEllipse(&rb, (float)dx, (float)dy, (float)dot_r, (float)dot_r);
    }

    HPEN pen = CreatePen(PS_SOLID, 1, CLR_SB_BDR);
    SelectObject(hdc, pen);
    MoveToEx(hdc, dis->rcItem.left, dis->rcItem.bottom - 1, nullptr);
    LineTo(hdc, dis->rcItem.right, dis->rcItem.bottom - 1);
    DeleteObject(pen);
}

// ============================================================
// List management
// ============================================================

static void rebuild_chat() {
    if (g_hwnd_overlay) ShowWindow(g_hwnd_overlay, SW_HIDE);
    g_overlay_idx = -1;
    auto* sd = cur_session();
    int top = (int)SendMessageW(app.hwnd_list, LB_GETTOPINDEX, 0, 0);
    SendMessageW(app.hwnd_list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(app.hwnd_list, LB_RESETCONTENT, 0, 0);
    if (sd) {
        for (size_t i = 0; i < sd->chat.size(); ++i)
            SendMessageW(app.hwnd_list, LB_ADDSTRING, 0, (LPARAM)L"");
    }
    if (top >= 0) SendMessageW(app.hwnd_list, LB_SETTOPINDEX, (WPARAM)top, 0);
    SendMessageW(app.hwnd_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(app.hwnd_list, nullptr, TRUE);
}

static void rebuild_sessions() {
    SendMessageW(app.hwnd_sess, WM_SETREDRAW, FALSE, 0);
    SendMessageW(app.hwnd_sess, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < g_sessions.size(); ++i)
        SendMessageW(app.hwnd_sess, LB_ADDSTRING, 0, (LPARAM)L"");
    SendMessageW(app.hwnd_sess, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(app.hwnd_sess, nullptr, TRUE);
}

static void remeasure() {
    RECT rc; GetClientRect(app.hwnd_list, &rc);
    auto* sd = cur_session();
    if (!sd) return;
    for (int i = 0; i < (int)sd->chat.size(); i++)
        SendMessageW(app.hwnd_list, LB_SETITEMHEIGHT, i, MAKELPARAM(item_height(i, rc.right), 0));
    InvalidateRect(app.hwnd_list, nullptr, TRUE);
}

static void scroll_end() {
    auto* sd = cur_session();
    if (sd && !sd->chat.empty())
        SendMessageW(app.hwnd_list, LB_SETTOPINDEX, (WPARAM)((int)sd->chat.size() - 1), 0);
}

static void select_session(int idx) {
    if (idx < 0 || idx >= (int)g_sessions.size()) return;
    g_sel_session = idx;
    g_sessions[idx].unread = 0;
    rebuild_chat();
    remeasure();
    scroll_end();
    InvalidateRect(app.hwnd_sess, nullptr, TRUE);

    std::wstring title = L"Task Queue \u2014 " + utf8_to_wide(g_sessions[idx].info.name);
    SetWindowTextW(app.hwnd, title.c_str());
}

// ============================================================
// Text overlay (selectable text like WeChat)
// ============================================================

static bool calc_bubble_text_rect(int idx, RECT& out_text) {
    auto* sd = cur_session();
    if (!sd || idx < 0 || idx >= (int)sd->chat.size()) return false;
    auto& item = sd->chat[idx];
    bool is_ai = (item.role == Role::ASSISTANT);

    RECT item_rc;
    SendMessageW(app.hwnd_list, LB_GETITEMRECT, idx, (LPARAM)&item_rc);
    int item_w = item_rc.right - item_rc.left;

    int px = dpi_scale(16);
    int py = dpi_scale(12);
    int max_bw = (int)(item_w * 0.75);
    int tw = max_bw - px * 2;
    if (tw < dpi_scale(60)) tw = dpi_scale(60);

    HDC hdc = GetDC(app.hwnd_list);
    SelectObject(hdc, app.font);
    RECT mrc = {0, 0, tw, 0};
    DrawTextW(hdc, item.text.c_str(), -1, &mrc, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL);
    int text_h = mrc.bottom;
    int text_w = mrc.right;
    ReleaseDC(app.hwnd_list, hdc);

    int bubble_w = text_w + px * 2;
    if (bubble_w > max_bw) bubble_w = max_bw;
    int min_w = dpi_scale(120);
    if (bubble_w < min_w) bubble_w = min_w;

    int tag_h = dpi_scale(22);
    int bubble_h = text_h + py * 2 + tag_h;

    RECT bubble;
    if (is_ai) {
        int ml = dpi_scale(16);
        bubble = { item_rc.left + ml, item_rc.top + dpi_scale(6),
                   item_rc.left + ml + bubble_w, item_rc.top + dpi_scale(6) + bubble_h };
    } else {
        int mr = dpi_scale(16);
        bubble = { item_rc.right - mr - bubble_w, item_rc.top + dpi_scale(6),
                   item_rc.right - mr, item_rc.top + dpi_scale(6) + bubble_h };
    }

    out_text = { bubble.left + px, bubble.top + py,
                 bubble.right - px, bubble.bottom - py - tag_h };
    return true;
}

static void hide_text_overlay() {
    if (g_hwnd_overlay && IsWindowVisible(g_hwnd_overlay))
        ShowWindow(g_hwnd_overlay, SW_HIDE);
    g_overlay_idx = -1;
}

static void show_text_overlay(int idx) {
    auto* sd = cur_session();
    if (!sd || idx < 0 || idx >= (int)sd->chat.size()) {
        hide_text_overlay();
        return;
    }
    RECT text_rc;
    if (!calc_bubble_text_rect(idx, text_rc)) {
        hide_text_overlay();
        return;
    }
    RECT list_rc;
    GetClientRect(app.hwnd_list, &list_rc);
    if (text_rc.top < 0 || text_rc.bottom > list_rc.bottom) {
        hide_text_overlay();
        return;
    }
    MapWindowPoints(app.hwnd_list, app.hwnd, (POINT*)&text_rc, 2);

    g_overlay_idx = idx;
    g_overlay_is_ai = (sd->chat[idx].role == Role::ASSISTANT);

    SetWindowTextW(g_hwnd_overlay, sd->chat[idx].text.c_str());
    MoveWindow(g_hwnd_overlay, text_rc.left, text_rc.top,
               text_rc.right - text_rc.left, text_rc.bottom - text_rc.top, TRUE);
    ShowWindow(g_hwnd_overlay, SW_SHOW);
    SetWindowPos(g_hwnd_overlay, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    InvalidateRect(g_hwnd_overlay, nullptr, TRUE);
}

// ============================================================
// Actions
// ============================================================

static void do_submit() {
    auto* sd = cur_session();
    if (!sd || !sd->alive) return;
    int len = GetWindowTextLengthW(app.hwnd_edit); if (!len) return;
    std::wstring text(len, L'\0');
    GetWindowTextW(app.hwnd_edit, &text[0], len + 1);
    std::string utf8 = flatten(wide_to_utf8(text));
    if (utf8.empty()) return;
    std::string prefix;
    if (g_active_cmd >= 0 && g_active_cmd < (int)g_commands.size())
        prefix = g_commands[g_active_cmd].prefix;
    if (prefix.empty())
        prefix = flatten(load_prompt_prefix());
    std::string to_send = prefix.empty() ? utf8 : (prefix + " " + utf8);
    if (!append_task_to_session(*sd, to_send)) return;

    std::wstring d = text;
    for (auto& c : d) if (c == L'\r' || c == L'\n') c = L' ';
    sd->chat.push_back({ d, now_str(), Status::PENDING, Role::USER });
    if (g_input_history.empty() || g_input_history.back() != text)
        g_input_history.push_back(text);
    if (g_input_history.size() > 100) g_input_history.erase(g_input_history.begin());
    g_history_pos = -1;
    g_history_draft.clear();
    SetWindowTextW(app.hwnd_edit, L"");
    SetFocus(app.hwnd_edit);
    rebuild_chat(); remeasure(); scroll_end();
}

static void do_edit(int idx) {
    auto* sd = cur_session();
    if (!sd || idx < 0 || idx >= (int)sd->chat.size()) return;
    auto& it = sd->chat[idx];
    if (it.status != Status::PENDING && it.status != Status::EXECUTING) return;
    int fi = file_idx_for(*sd, idx);
    SetWindowTextW(app.hwnd_edit, it.text.c_str());
    SetFocus(app.hwnd_edit);
    SendMessageW(app.hwnd_edit, EM_SETSEL, 0, -1);
    if (remove_at_session(*sd, fi)) {
        it.status = Status::EDITED;
        rebuild_chat(); remeasure(); scroll_end();
    }
}

static void do_delete(int idx) {
    auto* sd = cur_session();
    if (!sd || idx < 0 || idx >= (int)sd->chat.size()) return;
    auto& it = sd->chat[idx];
    if (it.status != Status::PENDING && it.status != Status::EXECUTING) return;
    int fi = file_idx_for(*sd, idx);
    if (remove_at_session(*sd, fi)) {
        sd->chat.erase(sd->chat.begin() + idx);
        rebuild_chat(); remeasure();
    }
}

static void do_copy(int idx) {
    auto* sd = cur_session();
    if (!sd || idx < 0 || idx >= (int)sd->chat.size()) return;
    const std::wstring& text = sd->chat[idx].text;
    if (text.empty()) return;
    if (!OpenClipboard(app.hwnd)) return;
    EmptyClipboard();
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    if (hMem) {
        wchar_t* p = (wchar_t*)GlobalLock(hMem);
        memcpy(p, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(hMem);
        SetClipboardData(CF_UNICODETEXT, hMem);
    }
    CloseClipboard();
}

// ============================================================
// Layout
// ============================================================

static void do_layout(int cw, int ch) {
    int m = dpi_scale(16);
    int pad = dpi_scale(14);
    int input_h = dpi_scale(88);
    int send_sz = dpi_scale(38);
    int cmd_h = g_commands.empty() ? 0 : dpi_scale(36);
    int qr_h = g_quick_replies.empty() ? 0 : dpi_scale(32);
    int search_h = g_search_visible ? dpi_scale(36) : 0;
    int frame_h = input_h + cmd_h + pad * 2;
    int bar_h = frame_h + qr_h + dpi_scale(2);

    app.sidebar_w = dpi_scale(220);
    int right_x = app.sidebar_w;
    int right_w = cw - app.sidebar_w;
    int list_h = ch - bar_h - search_h;

    MoveWindow(app.hwnd_sess, 0, 0, app.sidebar_w, ch, TRUE);

    int search_y = 0;
    if (g_search_visible && g_hwnd_search) {
        MoveWindow(g_hwnd_search, right_x + m, dpi_scale(4), right_w - m * 2, dpi_scale(28), TRUE);
        ShowWindow(g_hwnd_search, SW_SHOW);
        search_y = search_h;
    } else if (g_hwnd_search) {
        ShowWindow(g_hwnd_search, SW_HIDE);
    }

    MoveWindow(app.hwnd_list, right_x, search_y, right_w, list_h, TRUE);

    int fx = right_x + m;
    int fw = right_w - m * 2;

    int qr_y = search_y + list_h + dpi_scale(2);
    g_qr_bar_rect = { fx, qr_y, fx + fw, qr_y + qr_h };
    g_qr_chip_rects.clear();
    if (!g_quick_replies.empty()) {
        HDC hdc = GetDC(app.hwnd);
        SelectObject(hdc, app.font_tag);
        int cx = fx + dpi_scale(4);
        int cy = qr_y + dpi_scale(2);
        int chip_h = dpi_scale(26);
        int gap = dpi_scale(6);
        for (auto& qr : g_quick_replies) {
            SIZE sz;
            GetTextExtentPoint32W(hdc, qr.c_str(), (int)qr.size(), &sz);
            int chip_w = sz.cx + dpi_scale(20);
            g_qr_chip_rects.push_back({ cx, cy, cx + chip_w, cy + chip_h });
            cx += chip_w + gap;
        }
        ReleaseDC(app.hwnd, hdc);
    }

    int fy = qr_y + qr_h;
    int fh = frame_h;

    g_cmd_bar_rect = { fx + pad, fy + pad, fx + fw - pad, fy + pad + cmd_h };

    g_cmd_chip_rects.clear();
    if (!g_commands.empty()) {
        HDC hdc = GetDC(app.hwnd);
        SelectObject(hdc, app.font_sm);
        int cx = g_cmd_bar_rect.left + dpi_scale(4);
        int cy = g_cmd_bar_rect.top + dpi_scale(4);
        int chip_h = dpi_scale(28);
        int gap = dpi_scale(8);
        for (auto& cmd : g_commands) {
            SIZE sz;
            GetTextExtentPoint32W(hdc, cmd.name.c_str(), (int)cmd.name.size(), &sz);
            int chip_w = sz.cx + dpi_scale(24);
            g_cmd_chip_rects.push_back({ cx, cy, cx + chip_w, cy + chip_h });
            cx += chip_w + gap;
        }
        ReleaseDC(app.hwnd, hdc);
    }

    int edit_x = fx + pad;
    int edit_y = fy + pad + cmd_h;
    int edit_w = fw - pad * 2 - send_sz - dpi_scale(12);
    MoveWindow(app.hwnd_edit, edit_x, edit_y, edit_w, input_h, TRUE);

    int sx = fx + fw - pad - send_sz;
    int sy = fy + pad + cmd_h + (input_h - send_sz) / 2;
    MoveWindow(app.hwnd_send, sx, sy, send_sz, send_sz, TRUE);

    app.input_frame = { fx, fy, fx + fw, fy + fh };

    remeasure();
    InvalidateRect(app.hwnd, nullptr, TRUE);
}

// ============================================================
// Subclass procs
// ============================================================

static LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) { do_submit(); return 0; }
    if (msg == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN) && !g_input_history.empty()) {
        if (wp == VK_UP) {
            if (g_history_pos < 0) {
                int len = GetWindowTextLengthW(h);
                g_history_draft.resize(len);
                if (len) GetWindowTextW(h, &g_history_draft[0], len + 1);
                g_history_pos = (int)g_input_history.size() - 1;
            } else if (g_history_pos > 0) {
                g_history_pos--;
            }
            SetWindowTextW(h, g_input_history[g_history_pos].c_str());
            SendMessageW(h, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
            return 0;
        }
        if (wp == VK_DOWN && g_history_pos >= 0) {
            g_history_pos++;
            if (g_history_pos >= (int)g_input_history.size()) {
                g_history_pos = -1;
                SetWindowTextW(h, g_history_draft.c_str());
            } else {
                SetWindowTextW(h, g_input_history[g_history_pos].c_str());
            }
            SendMessageW(h, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
            return 0;
        }
    }
    if (msg == WM_PASTE) {
        if (IsClipboardFormatAvailable(CF_HDROP)) {
            if (!OpenClipboard(h)) return 0;
            HDROP hd = (HDROP)GetClipboardData(CF_HDROP); if (hd) insert_files(hd, h);
            CloseClipboard(); return 0;
        }
        if (IsClipboardFormatAvailable(CF_BITMAP)) {
            std::wstring p = save_clip_img(h);
            if (!p.empty()) { SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)p.c_str()); return 0; }
        }
    }
    if (msg == WM_SETFOCUS)  { app.edit_focus = true;  InvalidateRect(GetParent(h), &app.input_frame, TRUE); }
    if (msg == WM_KILLFOCUS) { app.edit_focus = false; InvalidateRect(GetParent(h), &app.input_frame, TRUE); }
    return CallWindowProcW(g_orig_edit, h, msg, wp, lp);
}

static LRESULT CALLBACK send_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEMOVE && !app.send_hover) {
        app.send_hover = true;
        TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 }; TrackMouseEvent(&t);
        InvalidateRect(h, nullptr, FALSE);
    }
    if (msg == WM_MOUSELEAVE) { app.send_hover = app.send_press = false; InvalidateRect(h, nullptr, FALSE); }
    if (msg == WM_LBUTTONDOWN) { app.send_press = true; InvalidateRect(h, nullptr, FALSE); }
    if (msg == WM_LBUTTONUP)   { app.send_press = false; InvalidateRect(h, nullptr, FALSE); }
    return CallWindowProcW(g_orig_send, h, msg, wp, lp);
}

static LRESULT CALLBACK sess_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_LBUTTONDOWN) {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int idx = LOWORD(SendMessageW(h, LB_ITEMFROMPOINT, 0, MAKELPARAM(pt.x, pt.y)));
        if (idx >= 0 && idx < (int)g_sessions.size()) {
            select_session(idx);
        }
    }
    return CallWindowProcW(g_orig_sess, h, msg, wp, lp);
}

static LRESULT CALLBACK list_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_VSCROLL || msg == WM_MOUSEWHEEL)
        hide_text_overlay();
    if (msg == WM_LBUTTONDOWN) {
        hide_text_overlay();
        LRESULT r = CallWindowProcW(g_orig_list, h, msg, wp, lp);
        int sel = (int)SendMessageW(h, LB_GETCURSEL, 0, 0);
        if (sel >= 0) show_text_overlay(sel);
        return r;
    }
    return CallWindowProcW(g_orig_list, h, msg, wp, lp);
}

static LRESULT CALLBACK overlay_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KILLFOCUS)
        hide_text_overlay();
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
        hide_text_overlay();
        SetFocus(app.hwnd_edit);
        return 0;
    }
    return CallWindowProcW(g_orig_overlay, h, msg, wp, lp);
}

static void toggle_search() {
    g_search_visible = !g_search_visible;
    RECT rc; GetClientRect(app.hwnd, &rc);
    do_layout(rc.right, rc.bottom);
    if (g_search_visible && g_hwnd_search) {
        SetFocus(g_hwnd_search);
        SendMessageW(g_hwnd_search, EM_SETSEL, 0, -1);
    } else {
        SetFocus(app.hwnd_edit);
    }
}

static void do_search_next() {
    if (!g_hwnd_search) return;
    int len = GetWindowTextLengthW(g_hwnd_search);
    if (!len) return;
    std::wstring text(len, L'\0');
    GetWindowTextW(g_hwnd_search, &text[0], len + 1);
    for (auto& c : text) c = towlower(c);
    auto* sd = cur_session();
    if (!sd) return;
    int start = (int)SendMessageW(app.hwnd_list, LB_GETCURSEL, 0, 0) + 1;
    for (int i = 0; i < (int)sd->chat.size(); i++) {
        int idx = (start + i) % (int)sd->chat.size();
        std::wstring lower = sd->chat[idx].text;
        for (auto& c : lower) c = towlower(c);
        if (lower.find(text) != std::wstring::npos) {
            SendMessageW(app.hwnd_list, LB_SETCURSEL, idx, 0);
            SendMessageW(app.hwnd_list, LB_SETTOPINDEX, idx, 0);
            return;
        }
    }
}

static LRESULT CALLBACK search_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { do_search_next(); return 0; }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) { toggle_search(); return 0; }
    return CallWindowProcW(g_orig_search, h, msg, wp, lp);
}

static void do_quick_reply(int idx) {
    auto* sd = cur_session();
    if (!sd || !sd->alive || idx < 0 || idx >= (int)g_quick_replies.size()) return;
    std::string utf8 = wide_to_utf8(g_quick_replies[idx]);
    if (utf8.empty()) return;
    std::string prefix;
    if (g_active_cmd >= 0 && g_active_cmd < (int)g_commands.size())
        prefix = g_commands[g_active_cmd].prefix;
    if (prefix.empty()) prefix = flatten(load_prompt_prefix());
    std::string to_send = prefix.empty() ? utf8 : (prefix + " " + utf8);
    if (!append_task_to_session(*sd, to_send)) return;
    sd->chat.push_back({ g_quick_replies[idx], now_str(), Status::PENDING, Role::USER });
    rebuild_chat(); remeasure(); scroll_end();
}

static void dispatch_task_to_session(SessionData& sd, TaskItem& task) {
    std::string text = wide_to_utf8(task.text);
    if (text.empty()) return;
    if (!append_task_to_session(sd, text)) return;
    task.status = "running";
    task.session_pid = sd.info.pid;
    save_shared_tasks();
    sd.chat.push_back({ task.text, now_str(), Status::PENDING, Role::USER });
    sd.idle_polls = 0;
    if (&sd == cur_session()) { rebuild_chat(); remeasure(); scroll_end(); }
}

static void check_and_dispatch_tasks() {
    bool changed = false;
    for (auto& task : g_shared_tasks) {
        if (task.status == "running") {
            bool found = false;
            for (auto& sd : g_sessions) {
                if (sd.info.pid == task.session_pid) {
                    found = true;
                    if (pending_count(sd) == 0) {
                        task.status = "done";
                        changed = true;
                    }
                    break;
                }
            }
            if (!found) { task.status = "done"; changed = true; }
        }
    }

    for (auto& sd : g_sessions) {
        if (!sd.alive || pending_count(sd) > 0) { sd.idle_polls = 0; continue; }
        if (!sd.chat.empty() && sd.chat.back().role == Role::ASSISTANT)
            sd.idle_polls++;
        else
            sd.idle_polls = 0;

        if (sd.idle_polls >= 3) {
            for (auto& task : g_shared_tasks) {
                if (task.status == "pending") {
                    dispatch_task_to_session(sd, task);
                    break;
                }
            }
        }
    }
    if (changed) save_shared_tasks();
}

// ============================================================
// Window proc
// ============================================================

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {

    case WM_CREATE: {
        app.hwnd = hwnd;
        app.br_bg      = CreateSolidBrush(CLR_BG);
        app.br_msg     = CreateSolidBrush(CLR_MSG_BG);
        app.br_ai      = CreateSolidBrush(CLR_AI_BG);
        app.br_bar     = CreateSolidBrush(CLR_BAR_BG);
        app.br_sidebar = CreateSolidBrush(CLR_SIDEBAR);

        NONCLIENTMETRICSW ncm = {}; ncm.cbSize = sizeof(ncm);
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);

        ncm.lfMessageFont.lfHeight = -dpi_scale(14);
        app.font = CreateFontIndirectW(&ncm.lfMessageFont);

        ncm.lfMessageFont.lfHeight = -dpi_scale(11);
        app.font_sm = CreateFontIndirectW(&ncm.lfMessageFont);

        ncm.lfMessageFont.lfHeight = -dpi_scale(14);
        ncm.lfMessageFont.lfWeight = FW_SEMIBOLD;
        app.font_bd = CreateFontIndirectW(&ncm.lfMessageFont);

        ncm.lfMessageFont.lfHeight = -dpi_scale(10);
        ncm.lfMessageFont.lfWeight = FW_MEDIUM;
        app.font_tag = CreateFontIndirectW(&ncm.lfMessageFont);

        auto ctrl = [&](const wchar_t* cls, const wchar_t* text,
                        DWORD st, DWORD ex = 0, HMENU id = nullptr) {
            HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | st,
                0, 0, 0, 0, hwnd, id, nullptr, nullptr);
            SendMessageW(h, WM_SETFONT, (WPARAM)app.font, TRUE); return h;
        };

        app.hwnd_sess = ctrl(L"LISTBOX", L"",
            LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | WS_VSCROLL,
            0, (HMENU)IDC_SESS);
        SendMessageW(app.hwnd_sess, LB_SETITEMHEIGHT, 0, MAKELPARAM(dpi_scale(52), 0));
        g_orig_sess = (WNDPROC)SetWindowLongPtrW(app.hwnd_sess, GWLP_WNDPROC, (LONG_PTR)sess_proc);

        app.hwnd_list = ctrl(L"LISTBOX", L"",
            WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT
            | LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS,
            0, (HMENU)IDC_LIST);
        g_orig_list = (WNDPROC)SetWindowLongPtrW(app.hwnd_list, GWLP_WNDPROC, (LONG_PTR)list_proc);

        g_hwnd_overlay = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(g_hwnd_overlay, WM_SETFONT, (WPARAM)app.font, TRUE);
        SendMessageW(g_hwnd_overlay, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));
        g_orig_overlay = (WNDPROC)SetWindowLongPtrW(g_hwnd_overlay, GWLP_WNDPROC, (LONG_PTR)overlay_proc);
        g_br_usr = CreateSolidBrush(CLR_USR_BG);

        app.hwnd_edit = ctrl(L"EDIT", L"",
            WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            0, (HMENU)IDC_EDIT);
        g_orig_edit = (WNDPROC)SetWindowLongPtrW(app.hwnd_edit, GWLP_WNDPROC, (LONG_PTR)edit_proc);

        app.hwnd_send = ctrl(L"BUTTON", L"",
            WS_TABSTOP | BS_OWNERDRAW, 0, (HMENU)IDC_SEND);
        g_orig_send = (WNDPROC)SetWindowLongPtrW(app.hwnd_send, GWLP_WNDPROC, (LONG_PTR)send_proc);

        g_hwnd_search = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | ES_AUTOHSCROLL | WS_BORDER,
            0, 0, 0, 0, hwnd, (HMENU)IDC_SEARCH, nullptr, nullptr);
        SendMessageW(g_hwnd_search, WM_SETFONT, (WPARAM)app.font, TRUE);
        SendMessageW(g_hwnd_search, EM_SETCUEBANNER, TRUE, (LPARAM)L"\U0001F50D Search... (Ctrl+F)");
        g_orig_search = (WNDPROC)SetWindowLongPtrW(g_hwnd_search, GWLP_WNDPROC, (LONG_PTR)search_proc);

        DragAcceptFiles(hwnd, TRUE);
        load_commands();
        load_quick_replies();
        load_shared_tasks();
        RECT rc; GetClientRect(hwnd, &rc);

        reload_sessions();
        rebuild_sessions();
        if (!g_sessions.empty()) select_session(0);

        do_layout(rc.right, rc.bottom);
        SetFocus(app.hwnd_edit);

        SetTimer(hwnd, IDT_POLL, 500, nullptr);
        return 0;
    }

    case WM_TIMER: {
        if (wp != IDT_POLL) break;

        reload_commands_if_changed();
        reload_qr_if_changed();
        reload_tasks_if_changed();

        int prev_count = (int)g_sessions.size();
        reload_sessions();
        if ((int)g_sessions.size() != prev_count) {
            rebuild_sessions();
            if (g_sel_session < 0 && !g_sessions.empty())
                select_session(0);
            else if (g_sel_session >= (int)g_sessions.size())
                select_session(g_sessions.empty() ? -1 : (int)g_sessions.size() - 1);
        }

        bool chat_changed = false;
        bool any_ai_added = false;
        for (int i = 0; i < (int)g_sessions.size(); i++) {
            auto& sd = g_sessions[i];
            int old_p = pending_count(sd);
            int old_n = (int)sd.chat.size();
            refresh_statuses(sd);
            bool ai_added = load_new_ai_replies(sd);
            if (ai_added) any_ai_added = true;
            if (ai_added && i != g_sel_session) sd.unread++;
            if (i == g_sel_session && (old_p != pending_count(sd) || old_n != (int)sd.chat.size())) {
                chat_changed = true;
                if (ai_added) { rebuild_chat(); remeasure(); scroll_end(); }
                else { rebuild_chat(); remeasure(); }
            }
        }
        if (any_ai_added && GetForegroundWindow() != app.hwnd) {
            FLASHWINFO fi = {};
            fi.cbSize = sizeof(fi);
            fi.hwnd = app.hwnd;
            fi.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
            fi.uCount = 3;
            FlashWindowEx(&fi);
            MessageBeep(MB_ICONINFORMATION);
        }

        check_and_dispatch_tasks();

        if (!chat_changed) {
            InvalidateRect(app.hwnd_sess, nullptr, TRUE);
        } else {
            InvalidateRect(app.hwnd_sess, nullptr, TRUE);
        }

        auto* sd = cur_session();
        std::wstring t = L"Task Queue";
        if (sd) {
            t += L" \u2014 " + utf8_to_wide(sd->info.name);
            int np = pending_count(*sd);
            if (np > 0) t += L" (" + std::to_wstring(np) + L" pending)";
        }
        SetWindowTextW(app.hwnd, t.c_str());
        return 0;
    }

    case WM_SIZE: do_layout(LOWORD(lp), HIWORD(lp)); return 0;

    case WM_LBUTTONDOWN: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        for (int i = 0; i < (int)g_cmd_chip_rects.size(); i++) {
            if (PtInRect(&g_cmd_chip_rects[i], pt)) {
                g_active_cmd = (g_active_cmd == i) ? -1 : i;
                InvalidateRect(hwnd, &app.input_frame, TRUE);
                SetFocus(app.hwnd_edit);
                return 0;
            }
        }
        for (int i = 0; i < (int)g_qr_chip_rects.size(); i++) {
            if (PtInRect(&g_qr_chip_rects[i], pt)) {
                do_quick_reply(i);
                return 0;
            }
        }
        break;
    }

    case WM_ERASEBKGND: {
        RECT rc; GetClientRect(hwnd, &rc);
        // Sidebar
        RECT sb = { 0, 0, app.sidebar_w, rc.bottom };
        FillRect((HDC)wp, &sb, app.br_sidebar);
        // Sidebar right border
        HBRUSH bd = CreateSolidBrush(CLR_SB_BDR);
        RECT bdr = { app.sidebar_w - 1, 0, app.sidebar_w, rc.bottom };
        FillRect((HDC)wp, &bdr, bd); DeleteObject(bd);
        // Chat area
        RECT chat_rc = { app.sidebar_w, 0, rc.right, app.input_frame.top };
        FillRect((HDC)wp, &chat_rc, app.br_bg);
        // Bottom bar
        RECT bar_rc = { app.sidebar_w, app.input_frame.top - 1, rc.right, rc.bottom };
        FillRect((HDC)wp, &bar_rc, app.br_bar);
        // Bar top line
        HBRUSH lb = CreateSolidBrush(CLR_BAR_TOP);
        RECT line = { app.sidebar_w, app.input_frame.top - 1, rc.right, app.input_frame.top };
        FillRect((HDC)wp, &line, lb); DeleteObject(lb);
        return 1;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
        if (app.input_frame.right > app.input_frame.left) {
            COLORREF bc = app.edit_focus ? CLR_INPUT_FOC : CLR_INPUT_BDR;
            int r = dpi_scale(24);
            int pw = app.edit_focus ? 2 : 1;
            draw_rounded_rect(hdc, app.input_frame, r, CLR_BG, bc, pw);
        }
        if (!g_commands.empty() && g_cmd_chip_rects.size() == g_commands.size()) {
            SetBkMode(hdc, TRANSPARENT);
            for (int i = 0; i < (int)g_commands.size(); i++) {
                RECT chip = g_cmd_chip_rects[i];
                bool sel = (i == g_active_cmd);
                COLORREF fill = sel ? CLR_ACCENT : CLR_BG;
                COLORREF bdr  = sel ? CLR_ACCENT : CLR_INPUT_BDR;
                COLORREF tc   = sel ? RGB(255, 255, 255) : CLR_TEXT;
                draw_rounded_rect(hdc, chip, dpi_scale(14), fill, bdr, 1);
                SetTextColor(hdc, tc);
                SelectObject(hdc, app.font_sm);
                DrawTextW(hdc, g_commands[i].name.c_str(), -1, &chip, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }
        if (!g_quick_replies.empty() && g_qr_chip_rects.size() == g_quick_replies.size()) {
            SetBkMode(hdc, TRANSPARENT);
            for (int i = 0; i < (int)g_quick_replies.size(); i++) {
                RECT chip = g_qr_chip_rects[i];
                COLORREF fill = CLR_BG;
                COLORREF bdr  = CLR_ACCENT;
                draw_rounded_rect(hdc, chip, dpi_scale(13), fill, bdr, 1);
                SetTextColor(hdc, CLR_ACCENT);
                SelectObject(hdc, app.font_tag);
                DrawTextW(hdc, g_quick_replies[i].c_str(), -1, &chip, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }
        EndPaint(hwnd, &ps); return 0;
    }

    case WM_MEASUREITEM: {
        auto* mis = (MEASUREITEMSTRUCT*)lp;
        if (mis->CtlType == ODT_LISTBOX) {
            if (mis->CtlID == IDC_LIST) {
                RECT rc; GetClientRect(app.hwnd_list, &rc);
                mis->itemHeight = item_height((int)mis->itemID, rc.right);
            }
            if (mis->CtlID == IDC_SESS) {
                mis->itemHeight = dpi_scale(52);
            }
        }
        return TRUE;
    }

    case WM_DRAWITEM: {
        auto* dis = (DRAWITEMSTRUCT*)lp;
        if (dis->CtlID == IDC_SESS) {
            if (dis->itemID != (UINT)-1) paint_session_item(dis);
            else { FillRect(dis->hDC, &dis->rcItem, app.br_sidebar); }
            return TRUE;
        }
        if (dis->CtlID == IDC_LIST) {
            if (dis->itemID != (UINT)-1) paint_chat_item(dis);
            else { FillRect(dis->hDC, &dis->rcItem, app.br_bg); }
            return TRUE;
        }
        if (dis->CtlID == IDC_SEND) {
            FillRect(dis->hDC, &dis->rcItem, app.br_bg);
            COLORREF bg = app.send_press ? CLR_SEND_BG : (app.send_hover ? CLR_SEND_HOV : CLR_SEND_BG);
            Gdiplus::Graphics g(dis->hDC);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::SolidBrush fb(Gdiplus::Color(GetRValue(bg), GetGValue(bg), GetBValue(bg)));
            float x = (float)dis->rcItem.left, y = (float)dis->rcItem.top;
            float w = (float)(dis->rcItem.right - dis->rcItem.left);
            float h = (float)(dis->rcItem.bottom - dis->rcItem.top);
            g.FillEllipse(&fb, x, y, w, h);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, RGB(255, 255, 255));
            SelectObject(dis->hDC, app.font_bd);
            RECT tr = dis->rcItem; tr.top -= dpi_scale(1);
            DrawTextW(dis->hDC, L"\u2191", -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND: {
        WORD id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDC_SEND && code == BN_CLICKED) do_submit();
        if (id == IDC_LIST && code == LBN_DBLCLK) do_edit((int)SendMessageW(app.hwnd_list, LB_GETCURSEL, 0, 0));
        if (id == IDM_EDIT)   do_edit((int)SendMessageW(app.hwnd_list, LB_GETCURSEL, 0, 0));
        if (id == IDM_DELETE) do_delete((int)SendMessageW(app.hwnd_list, LB_GETCURSEL, 0, 0));
        if (id == IDM_COPY)   do_copy((int)SendMessageW(app.hwnd_list, LB_GETCURSEL, 0, 0));
        if (id == IDM_SET_PROMPT) open_prompt_editor();
        if (id == IDM_SET_COMMANDS) open_commands_editor();
        if (id == IDM_SET_QR) open_qr_editor();
        if (id == IDM_SET_TASKS) open_tasks_editor();
        return 0;
    }

    case WM_CONTEXTMENU: {
        if ((HWND)wp == app.hwnd_list) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            POINT cp = pt; ScreenToClient(app.hwnd_list, &cp);
            int idx = LOWORD(SendMessageW(app.hwnd_list, LB_ITEMFROMPOINT, 0, MAKELPARAM(cp.x, cp.y)));
            auto* sd = cur_session();
            if (sd && idx >= 0 && idx < (int)sd->chat.size()) {
                SendMessageW(app.hwnd_list, LB_SETCURSEL, idx, 0);
                HMENU m = CreatePopupMenu();
                AppendMenuW(m, MF_STRING, IDM_COPY, L"\U0001F4CB  Copy");
                auto& it = sd->chat[idx];
                if (it.role == Role::USER && (it.status == Status::PENDING || it.status == Status::EXECUTING)) {
                    AppendMenuW(m, MF_STRING, IDM_EDIT, L"\u270E  Edit");
                    AppendMenuW(m, MF_STRING, IDM_DELETE, L"\u2717  Delete");
                }
                AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(m, MF_STRING, IDM_SET_PROMPT, L"\u2699  Set Prompt Prefix");
                AppendMenuW(m, MF_STRING, IDM_SET_COMMANDS, L"\u2699  Set Commands");
                AppendMenuW(m, MF_STRING, IDM_SET_QR, L"\u2699  Set Quick Replies");
                AppendMenuW(m, MF_STRING, IDM_SET_TASKS, L"\u2699  Set Tasks");
                TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(m);
            } else {
                POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
                HMENU m = CreatePopupMenu();
                AppendMenuW(m, MF_STRING, IDM_SET_PROMPT, L"\u2699  Set Prompt Prefix");
                AppendMenuW(m, MF_STRING, IDM_SET_COMMANDS, L"\u2699  Set Commands");
                AppendMenuW(m, MF_STRING, IDM_SET_QR, L"\u2699  Set Quick Replies");
                AppendMenuW(m, MF_STRING, IDM_SET_TASKS, L"\u2699  Set Tasks");
                TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(m);
            }
        }
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        if ((HWND)lp == g_hwnd_overlay) {
            COLORREF bg = g_overlay_is_ai ? CLR_AI_BG : CLR_USR_BG;
            SetBkColor((HDC)wp, bg);
            SetTextColor((HDC)wp, CLR_TEXT);
            return (LRESULT)(g_overlay_is_ai ? app.br_bg : g_br_usr);
        }
        break;
    }
    case WM_CTLCOLOREDIT: {
        SetBkColor((HDC)wp, CLR_BG); SetTextColor((HDC)wp, CLR_TEXT);
        return (LRESULT)app.br_bg;
    }
    case WM_CTLCOLORLISTBOX: {
        if ((HWND)lp == app.hwnd_sess) return (LRESULT)app.br_sidebar;
        return (LRESULT)app.br_bg;
    }

    case WM_DROPFILES: {
        insert_files((HDROP)wp, app.hwnd_edit);
        DragFinish((HDROP)wp); SetFocus(app.hwnd_edit); return 0;
    }

    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        KillTimer(hwnd, IDT_POLL);
        if (app.font) DeleteObject(app.font);
        if (app.font_sm) DeleteObject(app.font_sm);
        if (app.font_bd) DeleteObject(app.font_bd);
        if (app.font_tag) DeleteObject(app.font_tag);
        if (app.br_bg) DeleteObject(app.br_bg);
        if (app.br_msg) DeleteObject(app.br_msg);
        if (app.br_ai) DeleteObject(app.br_ai);
        if (app.br_bar) DeleteObject(app.br_bar);
        if (app.br_sidebar) DeleteObject(app.br_sidebar);
        if (g_br_usr) DeleteObject(g_br_usr);
        for (auto& p : g_img_cache) delete p.second;
        g_img_cache.clear();
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================
// Entry
// ============================================================

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nShow) {
    Gdiplus::GdiplusStartupInput gi;
    Gdiplus::GdiplusStartup(&g_gdip, &gi, nullptr);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 2) app.exe_dir = argv[1];
    else { wchar_t ep[MAX_PATH]; GetModuleFileNameW(nullptr, ep, MAX_PATH); app.exe_dir = fs::path(ep).parent_path(); }
    if (argv) LocalFree(argv);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc); wc.lpfnWndProc = wnd_proc; wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"TaskQueueChatClass";
    if (!RegisterClassExW(&wc)) return 1;

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = (int)(sw * 0.50);
    int wh = (int)(sh * 0.75);
    if (ww < dpi_scale(700)) ww = dpi_scale(700);
    if (wh < dpi_scale(700)) wh = dpi_scale(700);

    CreateWindowExW(0, L"TaskQueueChatClass", L"Task Queue",
        WS_OVERLAPPEDWINDOW,
        (sw - ww) / 2, (sh - wh) / 2, ww, wh,
        nullptr, nullptr, hInst, nullptr);
    if (!app.hwnd) return 1;
    ShowWindow(app.hwnd, nShow);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        if (m.message == WM_KEYDOWN && m.wParam == VK_TAB) {
            HWND f = GetFocus(), n = GetNextDlgTabItem(app.hwnd, f, GetKeyState(VK_SHIFT) & 0x8000);
            if (n) { SetFocus(n); continue; }
        }
        if (m.message == WM_KEYDOWN && m.wParam == 'F' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            toggle_search();
            continue;
        }
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    Gdiplus::GdiplusShutdown(g_gdip);
    return (int)m.wParam;
}
