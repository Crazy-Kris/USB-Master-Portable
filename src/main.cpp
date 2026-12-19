// USB Master - portable Windows USB stick tool.
// Single .exe, no installer, no dependencies beyond Windows itself
// (chkdsk / format / fsutil / PowerShell Storage cmdlets).
//
// Safety model:
//  * Only removable drives are listed by default; C: is always refused.
//  * Destructive actions require typing the drive letter to confirm.
//  * PowerShell scripts re-verify the disk is a USB, non-system disk
//    immediately before touching it.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <commctrl.h>
#include <winioctl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <dwmapi.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cwctype>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "logic.h"

#pragma comment(lib, "comctl32.lib")

namespace {

constexpr wchar_t kClassName[] = L"UsbMasterMainWindow";
constexpr wchar_t kTitle[] = L"USB Master";
constexpr UINT WM_APP_LOG = WM_APP + 1;    // lParam: std::wstring*
constexpr UINT WM_APP_DONE = WM_APP + 2;   // wParam: exit code (int)
constexpr UINT WM_APP_STATUS = WM_APP + 3; // lParam: std::wstring*

enum ControlId {
    IDC_DRIVE_LIST = 1001,
    IDC_REFRESH,
    IDC_SHOW_FIXED,
    IDC_INFO,
    IDC_HEALTH,
    IDC_REPAIR,
    IDC_FORMAT,
    IDC_SPLIT,
    IDC_COMBINE,
    IDC_EJECT,
    IDC_FS_COMBO,
    IDC_LABEL_EDIT,
    IDC_QUICK,
    IDC_REBUILD,
    IDC_SPLIT_SIZE,
    IDC_LOG,
    IDC_CLEAR_LOG,
    IDC_CANCEL,
    IDC_STATUS,
};

struct DriveInfo {
    wchar_t letter = L'?';
    std::wstring label;
    std::wstring fileSystem;
    std::wstring model;
    ULONGLONG totalBytes = 0;
    ULONGLONG freeBytes = 0;
    UINT driveType = DRIVE_UNKNOWN;
    int diskNumber = -1;
};

HWND g_hwnd = nullptr;
HWND g_driveList = nullptr;
HWND g_info = nullptr;
HWND g_log = nullptr;
HWND g_status = nullptr;
HWND g_fsCombo = nullptr;
HWND g_labelEdit = nullptr;
HWND g_quickCheck = nullptr;
HWND g_rebuildCheck = nullptr;
HWND g_splitSizeEdit = nullptr;
HWND g_showFixedCheck = nullptr;
HWND g_cancelBtn = nullptr;
std::vector<HWND> g_actionButtons;
std::vector<DriveInfo> g_drives;
HFONT g_font = nullptr;
HFONT g_fontBold = nullptr;
HFONT g_fontBtn = nullptr;
HFONT g_fontMono = nullptr;
HWND g_title = nullptr;

std::atomic<bool> g_busy{false};
std::atomic<bool> g_cancel{false};
std::mutex g_processMutex;
HANDLE g_childProcess = nullptr;

std::wstring ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0,
                                nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n,
                        nullptr, nullptr);
    return s;
}

std::wstring FormatBytes(ULONGLONG bytes) {
    wchar_t buf[64];
    if (bytes >= (1ULL << 30))
        swprintf(buf, 64, L"%.2f GB", bytes / 1073741824.0);
    else if (bytes >= (1ULL << 20))
        swprintf(buf, 64, L"%.1f MB", bytes / 1048576.0);
    else
        swprintf(buf, 64, L"%llu B", (unsigned long long)bytes);
    return buf;
}

void PostLog(const std::wstring& text) {
    auto* copy = new std::wstring(text);
    if (!PostMessageW(g_hwnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(copy)))
        delete copy;
}

void PostStatus(const std::wstring& text) {
    auto* copy = new std::wstring(text);
    if (!PostMessageW(g_hwnd, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(copy)))
        delete copy;
}

void AppendLog(const std::wstring& text) {
    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, len, len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE,
                 reinterpret_cast<LPARAM>(text.c_str()));
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
}

void LogLine(const std::wstring& text) { AppendLog(text + L"\r\n"); }

// ---------------------------------------------------------------- drives ---

int GetDiskNumber(wchar_t letter) {
    std::wstring path = L"\\\\.\\";
    path += letter;
    path += L":";
    HANDLE h = CreateFileW(path.c_str(), 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    STORAGE_DEVICE_NUMBER number{};
    DWORD returned = 0;
    int result = -1;
    if (DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                        &number, sizeof(number), &returned, nullptr)) {
        result = (int)number.DeviceNumber;
    }
    CloseHandle(h);
    return result;
}

std::wstring GetDeviceModel(wchar_t letter) {
    std::wstring path = L"\\\\.\\";
    path += letter;
    path += L":";
    HANDLE h = CreateFileW(path.c_str(), 0,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return L"";
    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;
    char buffer[1024] = {};
    DWORD returned = 0;
    std::wstring model;
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query),
                        buffer, sizeof(buffer), &returned, nullptr)) {
        auto* desc = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(buffer);
        auto field = [&](DWORD offset) -> std::string {
            if (offset == 0 || offset >= sizeof(buffer)) return "";
            return std::string(buffer + offset);
        };
        std::string vendor = field(desc->VendorIdOffset);
        std::string product = field(desc->ProductIdOffset);
        std::string combined = vendor;
        if (!combined.empty() && !product.empty()) combined += " ";
        combined += product;
        // Trim trailing spaces some sticks pad with.
        while (!combined.empty() && combined.back() == ' ') combined.pop_back();
        model = ToWide(combined);
    }
    CloseHandle(h);
    return model;
}

std::vector<DriveInfo> EnumerateDrives(bool includeFixed) {
    std::vector<DriveInfo> result;
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask & (1u << i))) continue;
        wchar_t letter = static_cast<wchar_t>(L'A' + i);
        if (!usbmaster::IsSafeDriveLetter((char)letter)) continue;
        std::wstring root = std::wstring(1, letter) + L":\\";
        UINT type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_REMOVABLE && !(includeFixed && type == DRIVE_FIXED))
            continue;
        DriveInfo info;
        info.letter = letter;
        info.driveType = type;
        wchar_t label[MAX_PATH + 1] = {};
        wchar_t fs[MAX_PATH + 1] = {};
        if (GetVolumeInformationW(root.c_str(), label, MAX_PATH, nullptr,
                                  nullptr, nullptr, fs, MAX_PATH)) {
            info.label = label;
            info.fileSystem = fs;
        } else {
            info.label = L"(unreadable / RAW)";
            info.fileSystem = L"?";
        }
        ULARGE_INTEGER freeAvail{}, total{}, totalFree{};
        if (GetDiskFreeSpaceExW(root.c_str(), &freeAvail, &total, &totalFree)) {
            info.totalBytes = total.QuadPart;
            info.freeBytes = totalFree.QuadPart;
        }
        info.diskNumber = GetDiskNumber(letter);
        info.model = GetDeviceModel(letter);
        result.push_back(info);
    }
    return result;
}

const DriveInfo* SelectedDrive() {
    int sel = (int)SendMessageW(g_driveList, LB_GETCURSEL, 0, 0);
    if (sel < 0 || sel >= (int)g_drives.size()) return nullptr;
    return &g_drives[sel];
}

void UpdateInfoPane();

void RefreshDrives() {
    bool includeFixed =
        SendMessageW(g_showFixedCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_drives = EnumerateDrives(includeFixed);
    SendMessageW(g_driveList, LB_RESETCONTENT, 0, 0);
    for (const auto& d : g_drives) {
        std::wstring line = std::wstring(1, d.letter) + L":  " +
                            (d.label.empty() ? L"(no label)" : d.label) +
                            L"  [" + d.fileSystem + L"]  " +
                            FormatBytes(d.totalBytes) + L"  (" +
                            FormatBytes(d.freeBytes) + L" free)";
        if (d.driveType == DRIVE_FIXED) line += L"  [fixed]";
        SendMessageW(g_driveList, LB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(line.c_str()));
    }
    if (!g_drives.empty())
        SendMessageW(g_driveList, LB_SETCURSEL, 0, 0);
    UpdateInfoPane();
}

void UpdateInfoPane() {
    const DriveInfo* d = SelectedDrive();
    if (!d) {
        SetWindowTextW(g_info,
                       L"No USB drive found. Plug in a USB stick and click "
                       L"Refresh.");
        return;
    }
    std::wstring info = std::wstring(1, d->letter) + L":  " +
                        (d->label.empty() ? L"(no label)" : d->label) + L"\r\n" +
                        L"File system: " + d->fileSystem + L"\r\n" +
                        L"Capacity: " + FormatBytes(d->totalBytes) +
                        L"   Free: " + FormatBytes(d->freeBytes) + L"\r\n" +
                        L"Disk #: " +
                        (d->diskNumber >= 0 ? std::to_wstring(d->diskNumber)
                                            : std::wstring(L"unknown"));
    if (!d->model.empty()) info += L"\r\nDevice: " + d->model;
    SetWindowTextW(g_info, info.c_str());
}

// ------------------------------------------------------- confirm dialog ---

struct ConfirmState {
    std::wstring expected;  // e.g. L"E:"
    bool confirmed = false;
    HWND edit = nullptr;
};

LRESULT CALLBACK ConfirmProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<ConfirmState*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(15, 23, 42));
            static HBRUSH bg = CreateSolidBrush(RGB(248, 250, 252));
            return (LRESULT)bg;
        }
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            state = reinterpret_cast<ConfirmState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(state));
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK && state) {
                wchar_t buf[16] = {};
                GetWindowTextW(state->edit, buf, 16);
                std::wstring typed = buf;
                for (auto& c : typed) c = (wchar_t)towupper(c);
                if (typed == state->expected ||
                    typed == state->expected.substr(0, 1)) {
                    state->confirmed = true;
                    DestroyWindow(hwnd);
                } else {
                    MessageBoxW(hwnd,
                                L"That does not match. Type the drive letter "
                                L"exactly as shown, or press Cancel.",
                                kTitle, MB_OK | MB_ICONWARNING);
                }
            } else if (LOWORD(wp) == IDCANCEL) {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Modal "type the drive letter" confirmation for destructive actions.
bool ConfirmDestructive(const DriveInfo& drive, const std::wstring& action,
                        const std::wstring& warning) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = ConfirmProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"UsbMasterConfirm";
        wc.hbrBackground = CreateSolidBrush(RGB(248, 250, 252));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        registered = true;
    }
    ConfirmState state;
    state.expected = std::wstring(1, drive.letter) + L":";

    RECT parent{};
    GetWindowRect(g_hwnd, &parent);
    int w = 460, h = 250;
    int x = parent.left + ((parent.right - parent.left) - w) / 2;
    int y = parent.top + ((parent.bottom - parent.top) - h) / 2;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"UsbMasterConfirm",
                               L"Confirm - USB Master",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h,
                               g_hwnd, nullptr, GetModuleHandleW(nullptr),
                               &state);
    if (!dlg) return false;

    std::wstring text = action + L"\r\n\r\n" + warning +
                        L"\r\n\r\nTo continue, type " + state.expected +
                        L" below and click OK.";
    HWND label = CreateWindowExW(0, L"STATIC", text.c_str(),
                                 WS_CHILD | WS_VISIBLE, 16, 14, w - 32, 120,
                                 dlg, nullptr, GetModuleHandleW(nullptr),
                                 nullptr);
    SendMessageW(label, WM_SETFONT, (WPARAM)g_font, TRUE);
    state.edit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 16, 142, 120, 26,
        dlg, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(state.edit, WM_SETFONT, (WPARAM)g_font, TRUE);
    HWND ok = CreateWindowExW(0, L"BUTTON", L"OK",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                              w - 196, 180, 84, 30, dlg, (HMENU)IDOK,
                              GetModuleHandleW(nullptr), nullptr);
    HWND cancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                  w - 100, 180, 84, 30, dlg, (HMENU)IDCANCEL,
                                  GetModuleHandleW(nullptr), nullptr);
    SendMessageW(ok, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(cancel, WM_SETFONT, (WPARAM)g_font, TRUE);

    EnableWindow(g_hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(state.edit);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g_hwnd, TRUE);
    SetForegroundWindow(g_hwnd);
    return state.confirmed;
}

// ------------------------------------------------------------ job runner ---

struct Command {
    std::wstring commandLine;  // full command line
    bool utf8Output = false;   // PowerShell scripts emit UTF-8; console tools OEM
};

void SetBusyUi(bool busy) {
    for (HWND b : g_actionButtons) EnableWindow(b, !busy);
    EnableWindow(g_cancelBtn, busy);
}

// Runs one command, streaming its combined stdout/stderr into the log.
// Returns the process exit code, or -1 if it could not be started.
int RunCommand(const Command& cmd) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) {
        PostLog(L"Could not create output pipe.\r\n");
        return -1;
    }
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::wstring mutableCmd = cmd.commandLine;  // CreateProcess may modify it
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(writePipe);
    if (!ok) {
        CloseHandle(readPipe);
        PostLog(L"Could not start: " + cmd.commandLine + L"\r\n");
        return -1;
    }
    {
        std::lock_guard<std::mutex> lock(g_processMutex);
        g_childProcess = pi.hProcess;
    }

    std::string pending;
    char buffer[4096];
    DWORD read = 0;
    while (ReadFile(readPipe, buffer, sizeof(buffer), &read, nullptr) &&
           read > 0) {
        pending.append(buffer, read);
        // Flush complete lines so multi-byte / OEM text is not split badly.
        size_t lastNewline = pending.rfind('\n');
        if (lastNewline == std::string::npos && pending.size() < 8192) continue;
        std::string chunk = (lastNewline == std::string::npos)
                                ? pending
                                : pending.substr(0, lastNewline + 1);
        pending = (lastNewline == std::string::npos)
                      ? ""
                      : pending.substr(lastNewline + 1);
        UINT codePage = cmd.utf8Output ? CP_UTF8 : CP_OEMCP;
        int n = MultiByteToWideChar(codePage, 0, chunk.data(),
                                    (int)chunk.size(), nullptr, 0);
        if (n > 0) {
            std::wstring wide(n, L'\0');
            MultiByteToWideChar(codePage, 0, chunk.data(), (int)chunk.size(),
                                wide.data(), n);
            PostLog(wide);
        }
    }
    if (!pending.empty()) {
        UINT codePage = cmd.utf8Output ? CP_UTF8 : CP_OEMCP;
        int n = MultiByteToWideChar(codePage, 0, pending.data(),
                                    (int)pending.size(), nullptr, 0);
        if (n > 0) {
            std::wstring wide(n, L'\0');
            MultiByteToWideChar(codePage, 0, pending.data(),
                                (int)pending.size(), wide.data(), n);
            PostLog(wide);
            if (wide.empty() || wide.back() != L'\n') PostLog(L"\r\n");
        }
    }
    CloseHandle(readPipe);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    {
        std::lock_guard<std::mutex> lock(g_processMutex);
        g_childProcess = nullptr;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)exitCode;
}

void RunJobAsync(const std::wstring& title, std::vector<Command> commands) {
    if (g_busy.exchange(true)) return;
    g_cancel = false;
    SetBusyUi(true);
    SetWindowTextW(g_status, (L"Running: " + title).c_str());
    LogLine(L"");
    LogLine(L"=== " + title + L" ===");
    std::thread([title, commands = std::move(commands)]() {
        int lastCode = 0;
        for (const auto& cmd : commands) {
            if (g_cancel) break;
            lastCode = RunCommand(cmd);
        }
        PostMessageW(g_hwnd, WM_APP_DONE, (WPARAM)lastCode, 0);
    }).detach();
}

// Read-only surface scan: reads the whole volume and reports unreadable
// areas. Changes nothing on the stick. Returns 0 when fully readable.
// Runs as the second half of Health Check .
int SurfaceScanCore(const DriveInfo& drive) {
    PostLog(L"--- Surface scan (read-only): reading the whole stick ---\r\n");
    std::wstring path = L"\\\\.\\";
    path += drive.letter;
    path += L":";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        PostLog(L"Could not open the volume for reading (error " +
                std::to_wstring(GetLastError()) +
                L"). Try running as administrator.\r\n");
        return -1;
    }
    GET_LENGTH_INFORMATION length{};
    DWORD returned = 0;
    ULONGLONG total = drive.totalBytes;
    if (DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &length,
                        sizeof(length), &returned, nullptr)) {
        total = (ULONGLONG)length.Length.QuadPart;
    }
    PostLog(L"Scanning " + FormatBytes(total) +
            L" - this can take a while on large sticks.\r\n");
    constexpr DWORD kChunk = 1024 * 1024;
    std::vector<char> buffer(kChunk);
    ULONGLONG offset = 0;
    ULONGLONG badBytes = 0;
    int badChunks = 0;
    int lastPercent = -1;
    while (offset < total && !g_cancel) {
        DWORD toRead = (DWORD)std::min<ULONGLONG>(kChunk, total - offset);
        DWORD read = 0;
        LARGE_INTEGER pos{};
        pos.QuadPart = (LONGLONG)offset;
        SetFilePointerEx(h, pos, nullptr, FILE_BEGIN);
        if (!ReadFile(h, buffer.data(), toRead, &read, nullptr) ||
            read == 0) {
            ++badChunks;
            badBytes += toRead;
            if (badChunks <= 20) {
                PostLog(L"Unreadable area at offset " +
                        std::to_wstring(offset / (1024 * 1024)) +
                        L" MB\r\n");
            }
        }
        offset += toRead;
        int percent = total ? (int)(offset * 100 / total) : 100;
        if (percent >= lastPercent + 5) {
            lastPercent = percent;
            PostStatus(L"Surface scan: " + std::to_wstring(percent) +
                       L"%");
        }
    }
    CloseHandle(h);
    if (g_cancel) {
        PostLog(L"Surface scan cancelled.\r\n");
        return -2;
    }
    if (badChunks == 0) {
        PostLog(L"Result: whole volume readable. No bad areas found.\r\n");
    } else {
        PostLog(L"Result: " + std::to_wstring(badChunks) +
                L" unreadable area(s), about " + FormatBytes(badBytes) +
                L". Run \"Fix Bad Sectors\"; if errors remain, the stick "
                L"is likely failing - back up and replace it.\r\n");
    }
    return badChunks ? 1 : 0;
}

std::wstring DriveName(const DriveInfo& d);

// Health Check = fast checks (health status, dirty bit, read-only chkdsk)
// followed by the full read-only surface scan, in one action.
void RunHealthAsync(DriveInfo drive, std::vector<Command> commands) {
    if (g_busy.exchange(true)) return;
    g_cancel = false;
    SetBusyUi(true);
    SetWindowTextW(g_status, L"Running: health check");
    LogLine(L"");
    LogLine(L"=== Health check " + DriveName(drive) + L" ===");
    std::thread([drive, commands = std::move(commands)]() {
        int lastCode = 0;
        for (const auto& cmd : commands) {
            if (g_cancel) break;
            int code = RunCommand(cmd);
            if (code != 0) lastCode = code;
        }
        if (!g_cancel) {
            int scan = SurfaceScanCore(drive);
            if (scan != 0) lastCode = scan;
        }
        PostMessageW(g_hwnd, WM_APP_DONE, (WPARAM)lastCode, 0);
    }).detach();
}

// ---------------------------------------------------------------- actions ---

std::string SelectedFileSystem() {
    wchar_t buf[32] = {};
    GetWindowTextW(g_fsCombo, buf, 32);
    return ToUtf8(buf);
}

std::string EnteredLabel() {
    wchar_t buf[64] = {};
    GetWindowTextW(g_labelEdit, buf, 64);
    return ToUtf8(buf);
}

bool ValidateLabelAndFs(std::string& fs, std::string& label) {
    fs = SelectedFileSystem();
    label = EnteredLabel();
    if (!usbmaster::IsValidFileSystem(fs)) {
        MessageBoxW(g_hwnd, L"Choose a file system: FAT32, exFAT or NTFS.",
                    kTitle, MB_OK | MB_ICONWARNING);
        return false;
    }
    if (!usbmaster::IsValidLabel(label)) {
        MessageBoxW(g_hwnd,
                    L"Label must be 1-11 characters: letters, numbers, "
                    L"space, - or _.",
                    kTitle, MB_OK | MB_ICONWARNING);
        return false;
    }
    return true;
}

bool RequireDrive(DriveInfo& out) {
    const DriveInfo* d = SelectedDrive();
    if (!d) {
        MessageBoxW(g_hwnd, L"Select a USB drive first.", kTitle,
                    MB_OK | MB_ICONWARNING);
        return false;
    }
    out = *d;
    return true;
}

bool RequireDiskNumber(const DriveInfo& d) {
    if (d.diskNumber >= 0) return true;
    MessageBoxW(g_hwnd,
                L"Could not determine the disk number for this drive, so "
                L"partition operations are unavailable. Try Refresh, or run "
                L"as administrator.",
                kTitle, MB_OK | MB_ICONWARNING);
    return false;
}

std::wstring DriveName(const DriveInfo& d) {
    return std::wstring(1, d.letter) + L": (" +
           (d.label.empty() ? L"no label" : d.label) + L", " +
           FormatBytes(d.totalBytes) + L")";
}

void OnHealthCheck() {
    DriveInfo d;
    if (!RequireDrive(d)) return;
    char letter = (char)d.letter;
    std::vector<Command> cmds;
    cmds.push_back({ToWide(usbmaster::BuildPowerShellCommand(
                        usbmaster::BuildHealthInfoScript(letter, d.diskNumber))),
                    true});
    cmds.push_back({ToWide(usbmaster::BuildDirtyQueryCommand(letter)), false});
    cmds.push_back({ToWide(usbmaster::BuildChkdskScanCommand(letter)), false});
    RunHealthAsync(d, std::move(cmds));
}

void OnRepair() {
    DriveInfo d;
    if (!RequireDrive(d)) return;
    if (!ConfirmDestructive(
            d, L"Fix bad sectors on " + DriveName(d) + L"?",
            L"chkdsk /f /r will repair file-system errors and scan for bad "
            L"sectors, recovering readable data. The volume will be "
            L"dismounted. This can take a long time on large sticks. Back up "
            L"important files first."))
        return;
    RunJobAsync(L"Fix bad sectors " + DriveName(d),
                {{ToWide(usbmaster::BuildChkdskRepairCommand((char)d.letter)),
                  false}});
}

void OnFormat() {
    DriveInfo d;
    if (!RequireDrive(d)) return;
    std::string fs, label;
    if (!ValidateLabelAndFs(fs, label)) return;
    bool quick = SendMessageW(g_quickCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    bool rebuild =
        SendMessageW(g_rebuildCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (rebuild && !RequireDiskNumber(d)) return;
    std::wstring warning =
        rebuild
            ? L"REBUILD: the whole stick's partition table will be erased "
              L"and one fresh partition created. ALL data on the stick will "
              L"be lost."
            : L"ALL data on this volume will be erased.";
    if (!ConfirmDestructive(
            d,
            L"Force format " + DriveName(d) + L" as " + ToWide(fs) + L"?",
            warning))
        return;
    if (rebuild) {
        RunJobAsync(L"Force format (rebuild) " + DriveName(d),
                    {{ToWide(usbmaster::BuildPowerShellCommand(
                          usbmaster::BuildRebuildScript(d.diskNumber, fs, label,
                                                         quick))),
                      true}});
    } else {
        RunJobAsync(L"Force format " + DriveName(d),
                    {{ToWide(usbmaster::BuildFormatCommand(
                          (char)d.letter, fs, label, quick)),
                      false}});
    }
}

void OnSplit() {
    DriveInfo d;
    if (!RequireDrive(d)) return;
    if (!RequireDiskNumber(d)) return;
    std::string fs, label;
    if (!ValidateLabelAndFs(fs, label)) return;
    wchar_t buf[32] = {};
    GetWindowTextW(g_splitSizeEdit, buf, 32);
    long long sizeMB = wcstoll(buf, nullptr, 10);
    if (!usbmaster::IsValidSplitSizeMB(sizeMB)) {
        MessageBoxW(g_hwnd,
                    L"Enter the new partition size in MB (at least 100).",
                    kTitle, MB_OK | MB_ICONWARNING);
        return;
    }
    ULONGLONG sizeBytes = (ULONGLONG)sizeMB * 1024 * 1024;
    if (d.totalBytes > 0 && sizeBytes >= d.totalBytes) {
        MessageBoxW(g_hwnd,
                    L"The new partition must be smaller than the whole "
                    L"volume.",
                    kTitle, MB_OK | MB_ICONWARNING);
        return;
    }
    if (d.freeBytes > 0 && sizeBytes > d.freeBytes) {
        if (MessageBoxW(g_hwnd,
                        L"The new partition is larger than the free space "
                        L"reported. Shrinking will probably fail unless files "
                        L"are deleted first. Continue anyway?",
                        kTitle, MB_YESNO | MB_ICONWARNING) != IDYES)
            return;
    }
    if (!ConfirmDestructive(
            d,
            L"Split " + DriveName(d) + L": shrink it by " +
                std::to_wstring(sizeMB) + L" MB and create a new " +
                ToWide(fs) + L" partition (" + ToWide(label) + L")?",
            L"Existing files stay on the first partition, but back up "
            L"important data first - shrinking can fail if files cannot be "
            L"moved."))
        return;
    RunJobAsync(L"Split partition " + DriveName(d),
                {{ToWide(usbmaster::BuildPowerShellCommand(
                      usbmaster::BuildSplitScript((char)d.letter, d.diskNumber,
                                                   sizeMB, fs, label))),
                  true}});
}


// Combine mode picker: shown only when Combine / Extend is clicked,
// instead of taking space on the main window .
struct CombineState {
    std::wstring expected;
    int mode = -1;  // 0 = extend only, 1 = delete others then extend
    HWND radioSafe = nullptr;
    HWND radioDelete = nullptr;
    HWND edit = nullptr;
};

LRESULT CALLBACK CombineProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<CombineState*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = (HDC)wp;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(15, 23, 42));
            static HBRUSH bg = CreateSolidBrush(RGB(248, 250, 252));
            return (LRESULT)bg;
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            SetBkColor(dc, RGB(255, 255, 255));
            SetTextColor(dc, RGB(15, 23, 42));
            static HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
            return (LRESULT)bg;
        }
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            state = reinterpret_cast<CombineState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(state));
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK && state) {
                wchar_t buf[16] = {};
                GetWindowTextW(state->edit, buf, 16);
                std::wstring typed = buf;
                for (auto& c : typed) c = (wchar_t)towupper(c);
                if (typed != state->expected &&
                    typed != state->expected.substr(0, 1)) {
                    MessageBoxW(hwnd,
                                L"Type the drive letter exactly as shown, "
                                L"or press Cancel.",
                                kTitle, MB_OK | MB_ICONWARNING);
                    return 0;
                }
                state->mode =
                    SendMessageW(state->radioDelete, BM_GETCHECK, 0, 0) ==
                            BST_CHECKED
                        ? 1
                        : 0;
                DestroyWindow(hwnd);
            } else if (LOWORD(wp) == IDCANCEL) {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Returns chosen mode (0/1), or -1 if cancelled.
int ShowCombineDialog(const DriveInfo& drive) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = CombineProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"UsbMasterCombine";
        wc.hbrBackground = CreateSolidBrush(RGB(248, 250, 252));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        registered = true;
    }
    CombineState state;
    state.expected = std::wstring(1, drive.letter) + L":";

    RECT parent{};
    GetWindowRect(g_hwnd, &parent);
    int w = 560, h = 392;
    int x = parent.left + ((parent.right - parent.left) - w) / 2;
    int y = parent.top + ((parent.bottom - parent.top) - h) / 2;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"UsbMasterCombine",
                               L"Combine / Extend - USB Master",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, w, h,
                               g_hwnd, nullptr, GetModuleHandleW(nullptr),
                               &state);
    if (!dlg) return -1;
    auto add = [&](const wchar_t* cls, const std::wstring& text, DWORD style,
                   int cx, int cy, int cw, int ch, int id, HFONT font) {
        HWND ctl = CreateWindowExW(0, cls, text.c_str(),
                                   WS_CHILD | WS_VISIBLE | style, cx, cy, cw,
                                   ch, dlg, (HMENU)(INT_PTR)id,
                                   GetModuleHandleW(nullptr), nullptr);
        SendMessageW(ctl, WM_SETFONT, (WPARAM)font, TRUE);
        return ctl;
    };
    add(L"STATIC", L"Combine / extend " + DriveName(drive), 0, 20, 16,
        w - 40, 24, -1, g_fontBtn);
    add(L"STATIC", L"Choose how to combine:", 0, 20, 48, w - 40, 20, -1,
        g_font);

    state.radioSafe = add(L"BUTTON",
                          L"Extend into unallocated space only (safe)",
                          WS_TABSTOP | BS_AUTORADIOBUTTON | WS_GROUP, 20, 80,
                          w - 40, 24, 2001, g_fontBtn);
    SendMessageW(state.radioSafe, BM_SETCHECK, BST_CHECKED, 0);
    add(L"STATIC",
        L"Grows this partition into adjacent free space. Nothing is deleted.",
        0, 44, 106, w - 64, 20, -1, g_font);

    state.radioDelete = add(
        L"BUTTON", L"Delete other partitions on stick, then extend",
        WS_TABSTOP | BS_AUTORADIOBUTTON, 20, 142, w - 40, 24, 2002,
        g_fontBtn);
    add(L"STATIC",
        L"Every OTHER partition on this stick is DELETED (their data is "
        L"lost), then this partition extends into the freed space.",
        0, 44, 168, w - 64, 36, -1, g_font);

    add(L"STATIC",
        L"To continue, type " + state.expected + L" below and click Combine.",
        0, 20, 222, w - 40, 20, -1, g_font);
    state.edit = add(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 20, 248, 130,
                     30, 2003, g_font);
    add(L"BUTTON", L"Combine", WS_TABSTOP | BS_DEFPUSHBUTTON, w - 216, 300,
        96, 34, IDOK, g_font);
    add(L"BUTTON", L"Cancel", WS_TABSTOP, w - 108, 300, 88, 34, IDCANCEL,
        g_font);

    EnableWindow(g_hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(state.edit);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g_hwnd, TRUE);
    SetForegroundWindow(g_hwnd);
    return state.mode;
}

void OnCombine() {
    DriveInfo d;
    if (!RequireDrive(d)) return;
    if (!RequireDiskNumber(d)) return;
    int mode = ShowCombineDialog(d);
    if (mode < 0) return;  // cancelled
    RunJobAsync(L"Combine partitions " + DriveName(d),
                {{ToWide(usbmaster::BuildPowerShellCommand(
                      usbmaster::BuildCombineScript((char)d.letter,
                                                     d.diskNumber, mode))),
                  true}});
}

void OnEject() {
    DriveInfo d;
    if (!RequireDrive(d)) return;
    std::wstring path = L"\\\\.\\";
    path += d.letter;
    path += L":";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        LogLine(L"Could not open " + DriveName(d) + L" to eject it.");
        return;
    }
    DWORD returned = 0;
    BOOL locked = DeviceIoControl(h, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0,
                                  &returned, nullptr);
    BOOL dismounted = DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, nullptr, 0,
                                      nullptr, 0, &returned, nullptr);
    BOOL ejected = DeviceIoControl(h, IOCTL_STORAGE_EJECT_MEDIA, nullptr, 0,
                                   nullptr, 0, &returned, nullptr);
    CloseHandle(h);
    if (ejected || dismounted) {
        LogLine(L"Ejected " + DriveName(d) + L". Safe to unplug.");
    } else {
        LogLine(L"Eject failed" +
                std::wstring(locked ? L"" : L" (volume in use)") +
                L". Close files on the stick and try again.");
    }
    RefreshDrives();
}

void OnCancel() {
    g_cancel = true;
    std::lock_guard<std::mutex> lock(g_processMutex);
    if (g_childProcess) TerminateProcess(g_childProcess, 1);
    LogLine(L"Cancelling... (note: interrupting format/repair midway can "
            L"leave the stick needing a reformat)");
}

// -------------------------------------------------------------------- UI ---

HWND MakeControl(const wchar_t* cls, const wchar_t* text, DWORD style, int x,
                 int y, int w, int h, int id, HFONT font) {
    HWND hwnd = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x,
                                y, w, h, g_hwnd, (HMENU)(INT_PTR)id,
                                GetModuleHandleW(nullptr), nullptr);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)font, TRUE);
    return hwnd;
}

// --- light theme palette ---
constexpr COLORREF kBg = RGB(248, 250, 252);       // slate-50
constexpr COLORREF kPanel = RGB(255, 255, 255);    // white cards
constexpr COLORREF kPanelDeep = RGB(241, 245, 249);// slate-100 (log)
constexpr COLORREF kText = RGB(15, 23, 42);        // slate-900
constexpr COLORREF kMuted = RGB(100, 116, 139);    // slate-500
constexpr COLORREF kAccent = RGB(2, 132, 199);     // sky-600
constexpr COLORREF kBorder = RGB(203, 213, 225);   // slate-300

HBRUSH Brush(COLORREF c) {
    static std::vector<std::pair<COLORREF, HBRUSH>> cache;
    for (auto& e : cache)
        if (e.first == c) return e.second;
    HBRUSH b = CreateSolidBrush(c);
    cache.push_back({c, b});
    return b;
}

COLORREF Shade(COLORREF c, int delta) {
    auto clamp = [](int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); };
    return RGB(clamp(GetRValue(c) + delta), clamp(GetGValue(c) + delta),
               clamp(GetBValue(c) + delta));
}

LRESULT CALLBACK ButtonSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                UINT_PTR, DWORD_PTR) {
    if (msg == WM_MOUSEMOVE && !GetPropW(hwnd, L"hover")) {
        SetPropW(hwnd, L"hover", (HANDLE)1);
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (msg == WM_MOUSELEAVE) {
        RemovePropW(hwnd, L"hover");
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (msg == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

HWND MakeButton(const wchar_t* text, int x, int y, int w, int h, int id,
                COLORREF color) {
    HWND b = MakeControl(L"BUTTON", text,
                         WS_TABSTOP | BS_OWNERDRAW, x, y, w, h, id, g_fontBtn);
    SetWindowLongPtrW(b, GWLP_USERDATA, (LONG_PTR)color);
    SetWindowSubclass(b, ButtonSubclass, 1, 0);
    g_actionButtons.push_back(b);
    return b;
}

void DrawThemedButton(const DRAWITEMSTRUCT* di) {
    HWND hwnd = di->hwndItem;
    RECT rc = di->rcItem;
    bool disabled = (di->itemState & ODS_DISABLED) != 0;
    bool pressed = (di->itemState & ODS_SELECTED) != 0;
    bool hover = GetPropW(hwnd, L"hover") != nullptr;
    COLORREF base = (COLORREF)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (disabled) base = RGB(148, 163, 184);
    else if (pressed) base = Shade(base, -28);
    else if (hover) base = Shade(base, 22);

    HDC dc = di->hDC;
    FillRect(dc, &rc, Brush(kBg));
    HRGN rgn = CreateRoundRectRgn(rc.left, rc.top, rc.right, rc.bottom, 14, 14);
    FillRgn(dc, rgn, Brush(base));
    HBRUSH edge = CreateSolidBrush(Shade(base, 45));
    FrameRgn(dc, rgn, edge, 1, 1);
    DeleteObject(edge);
    DeleteObject(rgn);

    wchar_t text[128] = {};
    GetWindowTextW(hwnd, text, 128);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, disabled ? kMuted : RGB(255, 255, 255));
    SelectObject(dc, g_fontBtn);
    DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (di->itemState & ODS_FOCUS) {
        RECT focus = rc;
        InflateRect(&focus, -4, -4);
        DrawFocusRect(dc, &focus);
    }
}

void CreateControls() {
    const int margin = 24;
    const int width = 936;
    g_title = MakeControl(L"STATIC", L"USB Master", 0, margin, 14, 320, 38,
                          -1, g_fontBold);
    MakeControl(L"STATIC",
                L"Portable USB stick tool  v0.1  -  health, repair, format, "
                L"partitions",
                0, margin, 54, 640, 22, -2, g_font);

    MakeControl(L"STATIC", L"USB DRIVES", 0, margin, 100, 160, 20, -3,
                g_fontBtn);
    g_driveList = CreateWindowExW(
        0, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY |
            LBS_NOINTEGRALHEIGHT,
        margin, 126, 552, 110, g_hwnd, (HMENU)IDC_DRIVE_LIST,
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g_driveList, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_driveList, LB_SETITEMHEIGHT, 0, 26);
    SetWindowTheme(g_driveList, L"Explorer", nullptr);

    MakeButton(L"Refresh", 600, 126, 160, 38, IDC_REFRESH, RGB(100, 116, 139));
    g_showFixedCheck = MakeControl(
        L"BUTTON", L"Show fixed drives too (careful!)",
        WS_TABSTOP | BS_AUTOCHECKBOX, 600, 174, 320, 22, IDC_SHOW_FIXED,
        g_font);
    g_info = MakeControl(L"STATIC", L"", SS_LEFT, 600, 202, 360, 76, IDC_INFO,
                         g_font);

    // Action buttons (Health Check includes the full surface scan).
    int by = 292;
    MakeButton(L"Health Check", margin, by, 300, 44, IDC_HEALTH,
               RGB(13, 148, 136));
    MakeButton(L"Fix Bad Sectors", margin + 312, by, 300, 44, IDC_REPAIR,
               RGB(217, 119, 6));
    MakeButton(L"Eject Safely", margin + 624, by, 312, 44, IDC_EJECT,
               RGB(100, 116, 139));
    by += 56;
    MakeButton(L"Force Format", margin, by, 300, 44, IDC_FORMAT,
               RGB(220, 38, 38));
    MakeButton(L"Split Partition", margin + 312, by, 300, 44, IDC_SPLIT,
               RGB(37, 99, 235));
    MakeButton(L"Combine / Extend", margin + 624, by, 312, 44, IDC_COMBINE,
               RGB(124, 58, 237));

    // Options.
    int oy = by + 62;
    MakeControl(L"STATIC", L"File system:", 0, margin, oy + 5, 92, 20, -2,
                g_font);
    g_fsCombo = MakeControl(L"COMBOBOX", L"",
                            WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                            margin + 96, oy, 120, 140, IDC_FS_COMBO, g_font);
    for (const wchar_t* fs : {L"exFAT", L"FAT32", L"NTFS"})
        SendMessageW(g_fsCombo, CB_ADDSTRING, 0, (LPARAM)fs);
    SendMessageW(g_fsCombo, CB_SETCURSEL, 0, 0);
    SetWindowTheme(g_fsCombo, L"Explorer", nullptr);

    MakeControl(L"STATIC", L"Label:", 0, margin + 236, oy + 5, 48, 20, -2,
                g_font);
    g_labelEdit = CreateWindowExW(
        0, L"EDIT", L"USB",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, margin + 288, oy,
        130, 28, g_hwnd, (HMENU)IDC_LABEL_EDIT, GetModuleHandleW(nullptr),
        nullptr);
    SendMessageW(g_labelEdit, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_labelEdit, EM_SETLIMITTEXT, 11, 0);
    SetWindowTheme(g_labelEdit, L"Explorer", nullptr);

    g_quickCheck = MakeControl(L"BUTTON", L"Quick format",
                               WS_TABSTOP | BS_AUTOCHECKBOX, margin + 438,
                               oy + 3, 130, 22, IDC_QUICK, g_font);
    SendMessageW(g_quickCheck, BM_SETCHECK, BST_CHECKED, 0);
    g_rebuildCheck = MakeControl(
        L"BUTTON", L"Rebuild whole stick (wipe partition table)",
        WS_TABSTOP | BS_AUTOCHECKBOX, margin + 578, oy + 3, 358, 22,
        IDC_REBUILD, g_font);

    int oy2 = oy + 42;
    MakeControl(L"STATIC", L"New partition size (MB):", 0, margin, oy2 + 5,
                184, 20, -2, g_font);
    g_splitSizeEdit = CreateWindowExW(
        0, L"EDIT", L"1024",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
        margin + 190, oy2, 110, 28, g_hwnd, (HMENU)IDC_SPLIT_SIZE,
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g_splitSizeEdit, WM_SETFONT, (WPARAM)g_font, TRUE);
    SetWindowTheme(g_splitSizeEdit, L"Explorer", nullptr);

    MakeControl(L"STATIC",
                L"Combine mode is chosen when you click Combine / Extend.",
                0, margin + 324, oy2 + 5, 612, 20, -2, g_font);

    // Log.
    int ly = oy2 + 50;
    MakeControl(L"STATIC", L"LOG", 0, margin, ly + 4, 60, 20, -3, g_fontBtn);
    HWND clear = MakeButton(L"Clear log", margin + width - 196, ly - 2, 92, 30,
                            IDC_CLEAR_LOG, RGB(100, 116, 139));
    g_actionButtons.pop_back();  // clear stays usable while a job runs
    (void)clear;
    g_cancelBtn = MakeButton(L"Cancel", margin + width - 92, ly - 2, 92, 30,
                             IDC_CANCEL, RGB(153, 27, 27));
    g_actionButtons.pop_back();
    EnableWindow(g_cancelBtn, FALSE);
    g_log = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY |
            ES_AUTOVSCROLL,
        margin, ly + 32, width, 168, g_hwnd, (HMENU)IDC_LOG,
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g_log, WM_SETFONT, (WPARAM)g_fontMono, TRUE);
    SendMessageW(g_log, EM_SETLIMITTEXT, 0, 0);
    SetWindowTheme(g_log, L"Explorer", nullptr);

    g_status = MakeControl(L"STATIC", L"Ready.", 0, margin, ly + 208, width,
                           22, IDC_STATUS, g_font);
}

bool IsAdmin() {
    BOOL admin = FALSE;
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    PSID adminGroup = nullptr;
    if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &adminGroup)) {
        CheckTokenMembership(nullptr, adminGroup, &admin);
        FreeSid(adminGroup);
    }
    return admin == TRUE;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND: {
            HDC dc = (HDC)wp;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(dc, &rc, Brush(kBg));
            // Header band with a soft blue gradient + accent line.
            for (int y = 0; y < 88; ++y) {
                COLORREF c = RGB(224 + y / 3, 242 + y / 8, 254);
                RECT line{0, y, rc.right, y + 1};
                FillRect(dc, &line, Brush(c));
            }
            RECT accent{0, 88, rc.right, 91};
            FillRect(dc, &accent, Brush(kAccent));
            // Panel behind the log.
            {
                RECT logCard{18, 528, 966, 708};
                HRGN lr = CreateRoundRectRgn(logCard.left, logCard.top,
                                             logCard.right, logCard.bottom,
                                             16, 16);
                FillRgn(dc, lr, Brush(kPanelDeep));
                HBRUSH edge = CreateSolidBrush(kBorder);
                FrameRgn(dc, lr, edge, 1, 1);
                DeleteObject(edge);
                DeleteObject(lr);
            }
            // Card behind the drive info pane.
            RECT card{592, 196, 968, 284};
            HRGN rgn = CreateRoundRectRgn(card.left, card.top, card.right,
                                          card.bottom, 16, 16);
            FillRgn(dc, rgn, Brush(kPanel));
            HBRUSH cardEdge = CreateSolidBrush(kBorder);
            FrameRgn(dc, rgn, cardEdge, 1, 1);
            DeleteObject(cardEdge);
            DeleteObject(rgn);
            return 1;
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            HWND ctl = (HWND)lp;
            SetBkMode(dc, TRANSPARENT);
            if (ctl == g_info) {
                SetTextColor(dc, kText);
                return (LRESULT)Brush(kPanel);
            }
            int id = GetDlgCtrlID(ctl);
            SetTextColor(dc, ctl == g_title ? kText
                             : id == -3    ? kAccent
                                           : kMuted);
            return (LRESULT)GetStockObject(HOLLOW_BRUSH);
        }
        case WM_CTLCOLORBTN: {
            HDC dc = (HDC)wp;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, kText);
            return (LRESULT)Brush(kBg);
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = (HDC)wp;
            HWND ctl = (HWND)lp;
            bool log = ctl == g_log;
            SetBkColor(dc, log ? kPanelDeep : kPanel);
            SetTextColor(dc, log ? RGB(30, 64, 175) : kText);
            return (LRESULT)Brush(log ? kPanelDeep : kPanel);
        }
        case WM_DRAWITEM: {
            auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (di->CtlType == ODT_BUTTON) {
                DrawThemedButton(di);
                return TRUE;
            }
            return FALSE;
        }
        case WM_CREATE:
            g_hwnd = hwnd;
            CreateControls();
            RefreshDrives();
            LogLine(L"USB Master v0.1 ready. Select a USB drive, then "
                    L"choose an action. Health Check includes the full "
                    L"read-only surface scan.");
            if (!IsAdmin())
                LogLine(L"Note: not running as administrator - some actions "
                        L"(format, partitions, repair) may fail. Right-click "
                        L"the .exe and choose \"Run as administrator\".");
            LogLine(L"Warning: format / split / combine / rebuild erase data. "
                    L"Back up important files first.");
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDC_REFRESH:
                    RefreshDrives();
                    return 0;
                case IDC_SHOW_FIXED:
                    RefreshDrives();
                    return 0;
                case IDC_DRIVE_LIST:
                    if (HIWORD(wp) == LBN_SELCHANGE) UpdateInfoPane();
                    return 0;
                case IDC_HEALTH: OnHealthCheck(); return 0;
                case IDC_REPAIR: OnRepair(); return 0;
                case IDC_FORMAT: OnFormat(); return 0;
                case IDC_SPLIT: OnSplit(); return 0;
                case IDC_COMBINE: OnCombine(); return 0;
                case IDC_EJECT: OnEject(); return 0;
                case IDC_CANCEL: OnCancel(); return 0;
                case IDC_CLEAR_LOG:
                    SetWindowTextW(g_log, L"");
                    return 0;
            }
            return 0;
        case WM_APP_LOG: {
            auto* text = reinterpret_cast<std::wstring*>(lp);
            AppendLog(*text);
            delete text;
            return 0;
        }
        case WM_APP_STATUS: {
            auto* text = reinterpret_cast<std::wstring*>(lp);
            SetWindowTextW(g_status, text->c_str());
            delete text;
            return 0;
        }
        case WM_APP_DONE: {
            int code = (int)wp;
            g_busy = false;
            SetBusyUi(false);
            if (g_cancel) {
                LogLine(L"=== Cancelled ===");
                SetWindowTextW(g_status, L"Cancelled.");
            } else if (code == 0) {
                LogLine(L"=== Finished OK ===");
                SetWindowTextW(g_status, L"Finished OK.");
            } else {
                LogLine(L"=== Finished with errors (code " +
                        std::to_wstring(code) +
                        L"). Read the log above. ===");
                SetWindowTextW(g_status, L"Finished with errors - see log.");
            }
            RefreshDrives();
            return 0;
        }
        case WM_CLOSE:
            if (g_busy) {
                if (MessageBoxW(hwnd,
                                L"An operation is still running. Closing now "
                                L"may leave the stick in a bad state. Close "
                                L"anyway?",
                                kTitle,
                                MB_YESNO | MB_ICONWARNING) != IDYES)
                    return 0;
                OnCancel();
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int showCmd) {
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
    SetProcessDPIAware();

    g_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g_fontBold = CreateFontW(-30, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g_fontBtn = CreateFontW(-16, 0, 0, 0, 600, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g_fontMono = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.lpszClassName = kClassName;
    wc.hbrBackground = CreateSolidBrush(RGB(248, 250, 252));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    if (!RegisterClassW(&wc)) return 1;

    HWND hwnd = CreateWindowExW(0, kClassName, kTitle,
                                WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME &
                                    ~WS_MAXIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, 1000, 788, nullptr,
                                nullptr, instance, nullptr);
    if (!hwnd) return 1;
    BOOL darkTitle = FALSE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/,
                          &darkTitle, sizeof(darkTitle));
    ShowWindow(hwnd, showCmd);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return (int)msg.wParam;
}
