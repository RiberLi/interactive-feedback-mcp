// Task Queue GUI - ChatGPT-style chat window
// Enter=发送  Shift+Enter=换行  Ctrl+V=图片  拖拽=文件
// 简洁消息流 + 状态标签 + 底部输入栏
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include "common.h"
#include <ctime>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")

// ============================================================
// 颜色 (ChatGPT-inspired light theme)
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

// ============================================================
// 数据
// ============================================================

enum class Status { PENDING, EXECUTING, SENT, EDITED, DELETED };
enum class Role   { USER, ASSISTANT };

struct ChatItem {
    std::wstring text;
    std::wstring time_str;
    Status       status;
    Role         role = Role::USER;
};

// ============================================================
// 全局
// ============================================================

struct App {
    fs::path oneshot_path;
    fs::path log_path;
    std::streamoff log_offset = 0;
    HWND  hwnd       = nullptr;
    HWND  hwnd_list  = nullptr;
    HWND  hwnd_edit  = nullptr;
    HWND  hwnd_send  = nullptr;
    HFONT font       = nullptr;
    HFONT font_sm    = nullptr;
    HFONT font_bd    = nullptr;
    HFONT font_tag   = nullptr;
    HBRUSH br_bg     = nullptr;
    HBRUSH br_msg    = nullptr;
    HBRUSH br_ai     = nullptr;
    HBRUSH br_bar    = nullptr;
    bool send_hover  = false;
    bool send_press  = false;
    bool edit_focus  = false;
    RECT input_frame = {};
    int  prev_file_count = -1;
};

static App app;
static std::vector<ChatItem> g_chat;
static WNDPROC   g_orig_edit = nullptr;
static WNDPROC   g_orig_send = nullptr;
static ULONG_PTR g_gdip      = 0;

static const UINT_PTR IDC_LIST = 101;
static const UINT_PTR IDC_EDIT = 102;
static const UINT_PTR IDC_SEND = 103;
static const UINT_PTR IDT_POLL = 201;
static const UINT IDM_EDIT   = 301;
static const UINT IDM_DELETE = 302;

// ============================================================
// 工具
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

// ============================================================
// 文件操作
// ============================================================

struct Lock {
    HANDLE h = nullptr; bool ok = false;
    Lock() { h = CreateMutexW(nullptr, FALSE, L"Global\\FeedbackMCP_Oneshot");
        if (h) { DWORD w = WaitForSingleObject(h, 5000); ok = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED); } }
    ~Lock() { if (ok) ReleaseMutex(h); if (h) CloseHandle(h); }
    explicit operator bool() const { return ok; }
};

static bool write_rules(const std::vector<AutoReplyRule>& rules) {
    std::ofstream out(app.oneshot_path, std::ios::trunc | std::ios::binary);
    if (!out) return false;
    for (size_t i = 0; i < rules.size(); i++) {
        out << rules[i].timeout_seconds << '|' << rules[i].text;
        if (i + 1 < rules.size()) out << '\n';
    }
    return out.good();
}

static void signal_oneshot() {
    HANDLE evt = OpenEventW(EVENT_MODIFY_STATE, FALSE, ONESHOT_SIGNAL_EVENT);
    if (evt) { SetEvent(evt); CloseHandle(evt); }
}

static bool append_task(const std::string& task) {
    Lock lock; if (!lock) return false;
    bool nl = false;
    { std::ifstream ck(app.oneshot_path, std::ios::binary | std::ios::ate);
      if (ck && ck.tellg() > 0) { ck.seekg(-1, std::ios::end); char c; ck.get(c); nl = (c != '\n' && c != '\r'); } }
    std::ofstream out(app.oneshot_path, std::ios::app | std::ios::binary);
    if (!out) return false;
    if (nl) out << '\n';
    out << "0|" << task << '\n';
    out.close();
    signal_oneshot();
    return true;
}

static bool remove_at(int idx) {
    Lock lock; if (!lock) return false;
    auto rules = auto_reply_load(app.oneshot_path);
    if (idx < 0 || idx >= (int)rules.size()) return false;
    rules.erase(rules.begin() + idx);
    return write_rules(rules);
}

// ============================================================
// 状态追踪
// ============================================================

static int pending_count() {
    int c = 0; for (auto& i : g_chat) if (i.status == Status::PENDING || i.status == Status::EXECUTING) c++;
    return c;
}

static void refresh_statuses() {
    int file_n = (int)auto_reply_load(app.oneshot_path).size();
    int chat_p = pending_count();
    int consumed = chat_p - file_n;

    if (consumed > 0) {
        for (auto& it : g_chat) {
            if (consumed <= 0) break;
            if (it.status == Status::PENDING || it.status == Status::EXECUTING) {
                it.status = Status::SENT;
                consumed--;
            }
        }
    }

    // Mark the first pending as EXECUTING (currently being processed)
    bool found_exec = false;
    for (auto& it : g_chat) {
        if (it.status == Status::PENDING) {
            if (!found_exec) { it.status = Status::EXECUTING; found_exec = true; }
        }
    }
    // If no pending found but there's an executing, it's still executing
}

static std::wstring parse_time_from_log(const std::string& line) {
    // "[2026-03-16 18:22:06] [AI_REQUEST] ..." → "18:22"
    auto p1 = line.find(' ');
    if (p1 == std::string::npos) return now_str();
    auto p2 = line.find(']', p1);
    if (p2 == std::string::npos) return now_str();
    std::string ts = line.substr(p1 + 1, p2 - p1 - 1);
    // ts = "18:22:06"
    if (ts.size() >= 5) {
        std::wstring w = utf8_to_wide(ts.substr(0, 5));
        return w;
    }
    return now_str();
}

static std::string extract_log_content(const std::string& line) {
    // "[2026-03-16 18:22:06] [AI_REQUEST] content..." → "content..."
    size_t p = line.find("] [");
    if (p == std::string::npos) return "";
    p = line.find("] ", p + 2);
    if (p == std::string::npos) return "";
    return line.substr(p + 2);
}

static bool load_new_ai_replies() {
    if (!fs::exists(app.log_path)) return false;
    std::ifstream in(app.log_path, std::ios::binary);
    if (!in) return false;

    in.seekg(0, std::ios::end);
    std::streamoff end = in.tellg();
    if (end <= app.log_offset) return false;

    in.seekg(app.log_offset);
    bool added = false;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        if (line.find("[AI_REQUEST]") != std::string::npos) {
            std::string content = extract_log_content(line);
            if (content.empty()) continue;
            // Skip noise like "Task worker ready" / "Awaiting" / "Retrying"
            if (content.find("worker ready") != std::string::npos) continue;
            if (content.find("Awaiting") != std::string::npos) continue;
            if (content.find("Requesting next task") != std::string::npos) continue;
            if (content.find("retry") != std::string::npos || content.find("Retry") != std::string::npos) continue;
            if (content.find("Next task requested") != std::string::npos) continue;
            if (content.find("timed out") != std::string::npos) continue;

            std::wstring wtext = utf8_to_wide(content);
            if (wtext.size() > 500) wtext = wtext.substr(0, 497) + L"...";
            g_chat.push_back({ wtext, parse_time_from_log(line), Status::SENT, Role::ASSISTANT });
            added = true;
        }
    }
    app.log_offset = end;
    return added;
}

static int file_idx_for(int chat_idx) {
    int fi = 0;
    for (int i = 0; i < chat_idx; i++)
        if (g_chat[i].status == Status::PENDING || g_chat[i].status == Status::EXECUTING) fi++;
    return fi;
}

// ============================================================
// Owner-draw: 计算 & 绘制
// ============================================================

static int item_height(int idx, int w) {
    if (idx < 0 || idx >= (int)g_chat.size()) return dpi_scale(50);
    auto& item = g_chat[idx];
    bool is_ai = (item.role == Role::ASSISTANT);
    int mx = dpi_scale(is_ai ? 20 : 40);
    int px = dpi_scale(16);
    int max_bw = (int)(w * 0.75);
    int tw = max_bw - px * 2;
    if (tw < dpi_scale(60)) tw = dpi_scale(60);

    HDC hdc = GetDC(app.hwnd_list);
    SelectObject(hdc, app.font);
    RECT rc = {0, 0, tw, 0};
    DrawTextW(hdc, item.text.c_str(), -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL);
    ReleaseDC(app.hwnd_list, hdc);

    int tag_h = dpi_scale(22);
    return rc.bottom + px * 2 + tag_h + dpi_scale(12);
}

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

static void paint_item(DRAWITEMSTRUCT* dis) {
    if (dis->itemID >= (UINT)g_chat.size()) return;
    auto& item = g_chat[dis->itemID];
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

    // Measure text to size bubble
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
        // Left-aligned
        int ml = dpi_scale(16);
        bubble = { dis->rcItem.left + ml, dis->rcItem.top + dpi_scale(6),
                   dis->rcItem.left + ml + bubble_w, dis->rcItem.top + dpi_scale(6) + bubble_h };
    } else {
        // Right-aligned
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
    SetTextColor(hdc, CLR_TEXT);
    SelectObject(hdc, app.font);
    DrawTextW(hdc, item.text.c_str(), -1, &text_rc, DT_WORDBREAK | DT_EDITCONTROL);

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
// 列表
// ============================================================

static void rebuild() {
    int top = (int)SendMessageW(app.hwnd_list, LB_GETTOPINDEX, 0, 0);
    SendMessageW(app.hwnd_list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(app.hwnd_list, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < g_chat.size(); ++i)
        SendMessageW(app.hwnd_list, LB_ADDSTRING, 0, (LPARAM)L"");
    if (top >= 0) SendMessageW(app.hwnd_list, LB_SETTOPINDEX, (WPARAM)top, 0);
    SendMessageW(app.hwnd_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(app.hwnd_list, nullptr, TRUE);
}

static void remeasure() {
    RECT rc; GetClientRect(app.hwnd_list, &rc);
    for (int i = 0; i < (int)g_chat.size(); i++)
        SendMessageW(app.hwnd_list, LB_SETITEMHEIGHT, i, MAKELPARAM(item_height(i, rc.right), 0));
    InvalidateRect(app.hwnd_list, nullptr, TRUE);
}

static void scroll_end() {
    if (!g_chat.empty())
        SendMessageW(app.hwnd_list, LB_SETTOPINDEX, (WPARAM)((int)g_chat.size() - 1), 0);
}

// ============================================================
// 操作
// ============================================================

static void do_submit() {
    int len = GetWindowTextLengthW(app.hwnd_edit); if (!len) return;
    std::wstring text(len, L'\0');
    GetWindowTextW(app.hwnd_edit, &text[0], len + 1);
    std::string utf8 = flatten(wide_to_utf8(text));
    if (utf8.empty()) return;
    if (!append_task(utf8)) return;

    std::wstring d = text;
    for (auto& c : d) if (c == L'\r' || c == L'\n') c = L' ';
    if (d.size() > 300) d = d.substr(0, 297) + L"...";
    g_chat.push_back({ d, now_str(), Status::PENDING, Role::USER });
    SetWindowTextW(app.hwnd_edit, L"");
    SetFocus(app.hwnd_edit);
    rebuild(); remeasure(); scroll_end();
}

static void do_edit(int idx) {
    if (idx < 0 || idx >= (int)g_chat.size()) return;
    auto& it = g_chat[idx];
    if (it.status != Status::PENDING && it.status != Status::EXECUTING) return;
    int fi = file_idx_for(idx);
    SetWindowTextW(app.hwnd_edit, it.text.c_str());
    SetFocus(app.hwnd_edit);
    SendMessageW(app.hwnd_edit, EM_SETSEL, 0, -1);
    if (remove_at(fi)) {
        it.status = Status::EDITED;
        rebuild(); remeasure(); scroll_end();
    }
}

static void do_delete(int idx) {
    if (idx < 0 || idx >= (int)g_chat.size()) return;
    auto& it = g_chat[idx];
    if (it.status != Status::PENDING && it.status != Status::EXECUTING) return;
    int fi = file_idx_for(idx);
    if (remove_at(fi)) {
        g_chat.erase(g_chat.begin() + idx);
        rebuild(); remeasure();
    }
}

// ============================================================
// 布局
// ============================================================

static void do_layout(int cw, int ch) {
    int m = dpi_scale(16);
    int pad = dpi_scale(14);
    int input_h = dpi_scale(88);
    int send_sz = dpi_scale(38);
    int bar_h = input_h + pad * 2 + dpi_scale(2);
    int list_h = ch - bar_h;

    MoveWindow(app.hwnd_list, 0, 0, cw, list_h, TRUE);

    int fy = list_h + dpi_scale(1);
    int fx = m;
    int fw = cw - m * 2;
    int fh = input_h + pad * 2;

    int edit_x = fx + pad;
    int edit_y = fy + pad;
    int edit_w = fw - pad * 2 - send_sz - dpi_scale(12);
    MoveWindow(app.hwnd_edit, edit_x, edit_y, edit_w, input_h, TRUE);

    int sx = fx + fw - pad - send_sz;
    int sy = fy + pad + (input_h - send_sz) / 2;
    MoveWindow(app.hwnd_send, sx, sy, send_sz, send_sz, TRUE);

    app.input_frame = { fx, fy, fx + fw, fy + fh };

    remeasure();
    InvalidateRect(app.hwnd, nullptr, TRUE);
}

// ============================================================
// 子类
// ============================================================

static LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) { do_submit(); return 0; }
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

// ============================================================
// 窗口过程
// ============================================================

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {

    case WM_CREATE: {
        app.hwnd = hwnd;
        app.br_bg  = CreateSolidBrush(CLR_BG);
        app.br_msg = CreateSolidBrush(CLR_MSG_BG);
        app.br_ai  = CreateSolidBrush(CLR_AI_BG);
        app.br_bar = CreateSolidBrush(CLR_BAR_BG);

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

        app.hwnd_list = ctrl(L"LISTBOX", L"",
            WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT
            | LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS,
            0, (HMENU)IDC_LIST);

        app.hwnd_edit = ctrl(L"EDIT", L"",
            WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            0, (HMENU)IDC_EDIT);
        g_orig_edit = (WNDPROC)SetWindowLongPtrW(app.hwnd_edit, GWLP_WNDPROC, (LONG_PTR)edit_proc);

        app.hwnd_send = ctrl(L"BUTTON", L"",
            WS_TABSTOP | BS_OWNERDRAW, 0, (HMENU)IDC_SEND);
        g_orig_send = (WNDPROC)SetWindowLongPtrW(app.hwnd_send, GWLP_WNDPROC, (LONG_PTR)send_proc);

        DragAcceptFiles(hwnd, TRUE);
        RECT rc; GetClientRect(hwnd, &rc);
        do_layout(rc.right, rc.bottom);
        SetFocus(app.hwnd_edit);

        auto rules = auto_reply_load(app.oneshot_path);
        for (auto& r : rules)
            g_chat.push_back({ utf8_to_wide(r.text), now_str(), Status::PENDING, Role::USER });

        // Seek to end of existing log to avoid loading old history
        if (fs::exists(app.log_path)) {
            std::ifstream probe(app.log_path, std::ios::binary | std::ios::ate);
            if (probe) app.log_offset = probe.tellg();
        }

        if (!g_chat.empty()) { rebuild(); remeasure(); scroll_end(); }

        SetTimer(hwnd, IDT_POLL, 1000, nullptr);
        return 0;
    }

    case WM_TIMER: {
        if (wp != IDT_POLL) break;
        int old_p = pending_count();
        int old_n = (int)g_chat.size();
        refresh_statuses();
        bool ai_added = load_new_ai_replies();
        int new_p = pending_count();
        int new_n = (int)g_chat.size();
        if (old_p != new_p || old_n != new_n) {
            rebuild(); remeasure();
            if (ai_added) scroll_end();
        }

        std::wstring t = L"Task Queue";
        if (new_p > 0) t += L" \u2014 " + std::to_wstring(new_p) + L" pending";
        SetWindowTextW(app.hwnd, t.c_str());
        return 0;
    }

    case WM_SIZE: do_layout(LOWORD(lp), HIWORD(lp)); return 0;

    case WM_ERASEBKGND: {
        RECT rc; GetClientRect(hwnd, &rc);
        // List area
        RECT list_rc = rc; list_rc.bottom = app.input_frame.top;
        FillRect((HDC)wp, &list_rc, app.br_bg);
        // Bottom bar area
        RECT bar_rc = rc; bar_rc.top = app.input_frame.top - 1;
        FillRect((HDC)wp, &bar_rc, app.br_bar);
        // Top border of bar
        RECT line = { 0, app.input_frame.top - 1, rc.right, app.input_frame.top };
        HBRUSH lb = CreateSolidBrush(CLR_BAR_TOP);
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
        EndPaint(hwnd, &ps); return 0;
    }

    case WM_MEASUREITEM: {
        auto* mis = (MEASUREITEMSTRUCT*)lp;
        if (mis->CtlType == ODT_LISTBOX) {
            RECT rc; GetClientRect(app.hwnd_list, &rc);
            mis->itemHeight = item_height((int)mis->itemID, rc.right);
        }
        return TRUE;
    }

    case WM_DRAWITEM: {
        auto* dis = (DRAWITEMSTRUCT*)lp;
        if (dis->CtlID == IDC_LIST) {
            if (dis->itemID != (UINT)-1) paint_item(dis);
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
        return 0;
    }

    case WM_CONTEXTMENU: {
        if ((HWND)wp == app.hwnd_list) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            POINT cp = pt; ScreenToClient(app.hwnd_list, &cp);
            int idx = LOWORD(SendMessageW(app.hwnd_list, LB_ITEMFROMPOINT, 0, MAKELPARAM(cp.x, cp.y)));
            if (idx >= 0 && idx < (int)g_chat.size()
                && g_chat[idx].role == Role::USER
                && (g_chat[idx].status == Status::PENDING || g_chat[idx].status == Status::EXECUTING)) {
                SendMessageW(app.hwnd_list, LB_SETCURSEL, idx, 0);
                HMENU m = CreatePopupMenu();
                AppendMenuW(m, MF_STRING, IDM_EDIT, L"\u270E  Edit");
                AppendMenuW(m, MF_STRING, IDM_DELETE, L"\u2717  Delete");
                TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(m);
            }
        }
        return 0;
    }

    case WM_CTLCOLOREDIT: {
        SetBkColor((HDC)wp, CLR_BG); SetTextColor((HDC)wp, CLR_TEXT);
        return (LRESULT)app.br_bg;
    }
    case WM_CTLCOLORLISTBOX: return (LRESULT)app.br_bg;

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
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================
// 入口
// ============================================================

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nShow) {
    Gdiplus::GdiplusStartupInput gi;
    Gdiplus::GdiplusStartup(&g_gdip, &gi, nullptr);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    fs::path dir;
    if (argv && argc >= 2) dir = argv[1];
    else { wchar_t ep[MAX_PATH]; GetModuleFileNameW(nullptr, ep, MAX_PATH); dir = fs::path(ep).parent_path(); }
    if (argv) LocalFree(argv);
    app.oneshot_path = dir / "auto_reply_oneshot.txt";
    app.log_path     = dir / "feedback_log.txt";

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc); wc.lpfnWndProc = wnd_proc; wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"TaskQueueChatClass";
    if (!RegisterClassExW(&wc)) return 1;

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = (int)(sw * 0.45);
    int wh = (int)(sh * 0.75);
    if (ww < dpi_scale(560)) ww = dpi_scale(560);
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
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    Gdiplus::GdiplusShutdown(g_gdip);
    return (int)m.wParam;
}
