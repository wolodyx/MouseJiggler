#include <chrono>
#include <ctime>
#include <iostream>

#include "resource.h"
#include "version.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

struct JigglerOptions {
  std::chrono::milliseconds interval{ 5000 };
  int distancePixels{ 2 };
  bool verbose{ false };
  bool capslockSwitchesLayout{ false };
};

enum class ParseResult {
  Ok,
  HelpRequested,
  Error
};

constexpr long kMinIntervalSeconds = 1;
constexpr long kMaxIntervalSeconds = 3600;
constexpr long kMinDistancePixels = 1;
constexpr long kMaxDistancePixels = 1000;

// Per-user-session name so the jiggler stays single-instance per session.
constexpr wchar_t kInstanceMutexName[] = L"Local\\MouseJiggler.SingleInstance";

constexpr wchar_t kMainWindowClassName[] = L"MouseJiggler.MainWindow";
constexpr wchar_t kFrequencyWindowClassName[] = L"MouseJiggler.FrequencyWindow";
constexpr wchar_t kWindowTitle[] = L"MouseJiggler";

// Message sent by Shell_NotifyIcon to the hidden main window.
constexpr UINT kTrayCallbackMessage = WM_APP + 1;
// Message posted by the keyboard hook when CapsLock is pressed.
constexpr UINT kCapsLockMessage = WM_APP + 2;
constexpr UINT kTrayIconId = 1;
constexpr UINT_PTR kJiggleTimerId = 1;

constexpr int kFrequencyEditId = 2001;

constexpr UINT kCommandToggleEnabled = 1001;
constexpr UINT kCommandFrequencyCustom = 1003;
constexpr UINT kCommandExit = 1004;
constexpr UINT kCommandToggleCapsLockLayout = 1005;
constexpr UINT kCommandFrequencyPresetBase = 1100;

constexpr long kFrequencyPresetsSeconds[] = { 1, 2, 5, 10, 30, 60 };

// Holds the named mutex that marks this process as the running instance. The
// mutex is owned by the OS for as long as the handle stays open, so it is
// released even if the process crashes or is killed.
class SingleInstanceGuard {
public:
  enum class Result {
    Acquired,
    AlreadyRunning,
    Failed
  };

  SingleInstanceGuard() = default;
  ~SingleInstanceGuard() { Reset(); }

  SingleInstanceGuard(const SingleInstanceGuard&) = delete;
  SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;

  Result Acquire() {
    Reset();

    HANDLE handle = CreateMutexW(nullptr, FALSE, kInstanceMutexName);
    if (handle == nullptr) {
      m_error = GetLastError();
      return Result::Failed;
    }

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
      CloseHandle(handle);
      return Result::AlreadyRunning;
    }

    m_handle = handle;
    return Result::Acquired;
  }

  DWORD ErrorCode() const { return m_error; }

private:
  void Reset() {
    if (m_handle != nullptr) {
      CloseHandle(m_handle);
      m_handle = nullptr;
    }
  }

  HANDLE m_handle = nullptr;
  DWORD m_error = ERROR_SUCCESS;
};

void PrintUsage() {
  std::cout <<
    "Usage: MouseJiggler [--interval <seconds>] [--distance <pixels>] [--verbose]\n"
    "                   [--capslock-layout]\n"
    "\n"
    "Moves the mouse pointer once every interval so the system is not\n"
    "considered idle. The application adds an icon to the notification area;\n"
    "right-click it to enable/disable jiggling, change the frequency, show\n"
    "the current options or exit. Press Ctrl+C to stop.\n"
    "\n"
    "Only one instance can run at a time; launching another copy exits\n"
    "immediately and leaves the running instance untouched.\n"
    "\n"
    "Options:\n"
    "  -i, --interval <seconds>  Seconds between jiggles (1-3600, default 5).\n"
    "  -d, --distance <pixels>   Pixels moved per jiggle (1-1000, default 2).\n"
    "  -v, --verbose             Print status output (disabled by default).\n"
    "      --capslock-layout     Use CapsLock to switch keyboard layouts.\n"
    "  -h, --help                Show this help text.\n";
}

bool TryParseLong(std::string_view text, long minimum, long maximum, long& value) {
  long parsed = 0;
  const char* first = text.data();
  const char* last = text.data() + text.size();
  const std::from_chars_result result = std::from_chars(first, last, parsed);
  if (result.ec != std::errc{} || result.ptr != last || parsed < minimum || parsed > maximum) {
    return false;
  }

  value = parsed;
  return true;
}

void PrintJiggle(unsigned long long count) {
  const std::time_t now = std::time(nullptr);
  std::tm local = {};
  localtime_s(&local, &now);

  char timestamp[16] = {};
  std::strftime(timestamp, sizeof(timestamp), "%H:%M:%S", &local);
  std::cout << '[' << timestamp << "] jiggle #" << count << std::endl;
}

// Runtime state shared by the notification-area icon, the menu commands and
// the jiggle timer.
struct JigglerState {
  JigglerOptions options;
  bool enabled = true;
  LONG step = 0;
  unsigned long long jiggleCount = 0;
  bool pointerAvailable = true;
  bool capslockSwitchesLayout = false;
  HHOOK keyboardHook = nullptr;
  bool capsLockDown = false;
  HWND window = nullptr;
  HWND frequencyWindow = nullptr;
  HICON enabledIcon = nullptr;
  HICON disabledIcon = nullptr;
  bool enabledIconOwned = false;
  bool disabledIconOwned = false;
  UINT taskbarCreatedMessage = 0;
};

JigglerState g_state;

long SecondsFromInterval() {
  return static_cast<long>(
    std::chrono::duration_cast<std::chrono::seconds>(g_state.options.interval).count());
}

UINT IntervalMilliseconds() {
  return static_cast<UINT>(
    std::chrono::duration_cast<std::chrono::milliseconds>(g_state.options.interval).count());
}

NOTIFYICONDATAW MakeTrayData() {
  NOTIFYICONDATAW data = {};
  data.cbSize = sizeof(data);
  data.hWnd = g_state.window;
  data.uID = kTrayIconId;
  return data;
}

const wchar_t* TrayTooltip() {
  static wchar_t tooltip[128] = {};
  swprintf_s(tooltip, L"MouseJiggler %s (%s)", MOUSEJIGGLER_VERSION,
    g_state.enabled ? L"enabled" : L"disabled");
  return tooltip;
}

HICON LoadTrayIcon(int resourceId, bool& owned) {
  const int width = GetSystemMetrics(SM_CXSMICON);
  const int height = GetSystemMetrics(SM_CYSMICON);
  HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
    MAKEINTRESOURCEW(resourceId), IMAGE_ICON, width, height, 0));
  owned = icon != nullptr;
  if (icon == nullptr)
  {
    // IDI_APPLICATION as a wide resource id (the project does not define UNICODE).
    icon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
  }
  return icon;
}

void LoadTrayIcons() {
  g_state.enabledIcon = LoadTrayIcon(IDI_MOUSEJIGGLER, g_state.enabledIconOwned);
  g_state.disabledIcon = LoadTrayIcon(IDI_MOUSEJIGGLER_DISABLED, g_state.disabledIconOwned);
}

void DestroyTrayIcons() {
  if (g_state.enabledIconOwned) {
    DestroyIcon(g_state.enabledIcon);
  }
  if (g_state.disabledIconOwned) {
    DestroyIcon(g_state.disabledIcon);
  }
  g_state.enabledIcon = nullptr;
  g_state.disabledIcon = nullptr;
  g_state.enabledIconOwned = false;
  g_state.disabledIconOwned = false;
}

HICON CurrentTrayIcon() {
  return g_state.enabled ? g_state.enabledIcon : g_state.disabledIcon;
}

void UpdateTrayIcon() {
  NOTIFYICONDATAW data = MakeTrayData();
  data.uFlags = NIF_ICON | NIF_TIP;
  data.hIcon = CurrentTrayIcon();
  wcscpy_s(data.szTip, TrayTooltip());
  Shell_NotifyIconW(NIM_MODIFY, &data);
}

void AddTrayIcon() {
  NOTIFYICONDATAW data = MakeTrayData();
  data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  data.uCallbackMessage = kTrayCallbackMessage;
  data.hIcon = CurrentTrayIcon();
  wcscpy_s(data.szTip, TrayTooltip());
  Shell_NotifyIconW(NIM_ADD, &data);
}

void RemoveTrayIcon() {
  NOTIFYICONDATAW data = MakeTrayData();
  Shell_NotifyIconW(NIM_DELETE, &data);
}

void PerformJiggle() {
  INPUT input = {};
  input.type = INPUT_MOUSE;
  input.mi.dx = g_state.step;
  input.mi.dy = 0;
  input.mi.dwFlags = MOUSEEVENTF_MOVE;

  if (SendInput(1, &input, sizeof(input)) == 1) {
    if (!g_state.pointerAvailable) {
      if (g_state.options.verbose) {
        std::cout << "Mouse input is available again." << std::endl;
      }
      g_state.pointerAvailable = true;
    }

    // Alternate the direction so the pointer stays where the user left it.
    g_state.step = -g_state.step;
    ++g_state.jiggleCount;
    if (g_state.options.verbose) {
      PrintJiggle(g_state.jiggleCount);
    }
  }
  else if (g_state.pointerAvailable) {
    // SendInput fails while the workstation is locked; keep retrying.
    if (g_state.options.verbose) {
      std::cerr << "Warning: unable to move the pointer (error " << GetLastError()
            << "). Retrying..." << std::endl;
    }
    g_state.pointerAvailable = false;
  }
}

void SwitchKeyboardLayout() {
  HWND foreground = GetForegroundWindow();
  if (foreground == nullptr)
    return;

  const DWORD threadId = GetWindowThreadProcessId(foreground, nullptr);
  const HKL current = GetKeyboardLayout(threadId);

  HKL layouts[64] = {};
  const int count = GetKeyboardLayoutList(ARRAYSIZE(layouts), layouts);
  if (count <= 1)
    return;

  // Drop duplicates so each layout appears once in the cycle.
  int uniqueCount = 0;
  for (int i = 0; i < count; ++i) {
    bool duplicate = false;
    for (int j = 0; j < uniqueCount; ++j) {
      if (layouts[j] == layouts[i]) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate)
      layouts[uniqueCount++] = layouts[i];
  }
  if (uniqueCount <= 1)
    return;

  int nextIndex = 0;
  for (int i = 0; i < uniqueCount; ++i) {
    if (layouts[i] == current) {
      nextIndex = (i + 1) % uniqueCount;
      break;
    }
  }

  PostMessageW(foreground, WM_INPUTLANGCHANGEREQUEST, 0,
    reinterpret_cast<LPARAM>(layouts[nextIndex]));
  if (g_state.options.verbose)
    std::cout << "Keyboard layout switched." << std::endl;
}

LRESULT CALLBACK KeyboardHookProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION) {
    const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    if (info->vkCode == VK_CAPITAL && (info->flags & LLKHF_INJECTED) == 0) {
      const bool keyDown = wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN;
      const bool keyUp = wParam == WM_KEYUP || wParam == WM_SYSKEYUP;
      if (keyDown) {
        // Ignore auto-repeat while the key is held down.
        if (!g_state.capsLockDown) {
          g_state.capsLockDown = true;
          if (g_state.window != nullptr)
            PostMessageW(g_state.window, kCapsLockMessage, 0, 0);
        }
        return 1;
      }
      if (keyUp) {
        g_state.capsLockDown = false;
        return 1;
      }
    }
  }
  return CallNextHookEx(g_state.keyboardHook, code, wParam, lParam);
}

bool InstallKeyboardHook() {
  if (g_state.keyboardHook != nullptr)
    return true;

  g_state.keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardHookProc,
    GetModuleHandleW(nullptr), 0);
  g_state.capsLockDown = false;
  if (g_state.keyboardHook == nullptr) {
    std::cerr << "Warning: unable to install the keyboard hook (error " << GetLastError()
          << ")." << std::endl;
    return false;
  }
  return true;
}

void UninstallKeyboardHook() {
  if (g_state.keyboardHook != nullptr) {
    UnhookWindowsHookEx(g_state.keyboardHook);
    g_state.keyboardHook = nullptr;
  }
  g_state.capsLockDown = false;
}

void SetCapsLockLayoutEnabled(bool enabled) {
  if (g_state.capslockSwitchesLayout == enabled)
    return;

  g_state.capslockSwitchesLayout = enabled;
  if (enabled) {
    InstallKeyboardHook();
  }
  else {
    UninstallKeyboardHook();
  }

  if (g_state.options.verbose) {
    std::cout << "CapsLock layout: " << (enabled ? "on" : "off") << std::endl;
  }
}

void RestartTimer() {
  if (g_state.window == nullptr)
    return;

  KillTimer(g_state.window, kJiggleTimerId);
  if (g_state.enabled)
    SetTimer(g_state.window, kJiggleTimerId, IntervalMilliseconds(), nullptr);
}

void SetIntervalSeconds(long seconds) {
  g_state.options.interval = std::chrono::seconds(seconds);
  RestartTimer();
  if (g_state.options.verbose)
    std::cout << "Interval set to " << seconds << " s." << std::endl;
}

void ToggleEnabled() {
  g_state.enabled = !g_state.enabled;
  RestartTimer();
  if (g_state.enabled)
    PerformJiggle();
  UpdateTrayIcon();
  if (g_state.options.verbose)
    std::cout << "Jiggling " << (g_state.enabled ? "enabled." : "disabled.") << std::endl;
}

void ApplyFrequencyFromWindow(HWND window) {
  wchar_t text[16] = {};
  GetDlgItemTextW(window, kFrequencyEditId, text, ARRAYSIZE(text));

  wchar_t* end = nullptr;
  const long seconds = wcstol(text, &end, 10);
  if (end == text || (end != nullptr && *end != L'\0') || seconds < kMinIntervalSeconds ||
    seconds > kMaxIntervalSeconds) {
    MessageBoxW(window, L"Enter a whole number of seconds between 1 and 3600.", kWindowTitle,
      MB_OK | MB_ICONWARNING);
    SetFocus(GetDlgItem(window, kFrequencyEditId));
    return;
  }

  SetIntervalSeconds(seconds);
  DestroyWindow(window);
}

LRESULT CALLBACK FrequencyWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
  switch (message) {
  case WM_CREATE: {
    HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window, GWLP_HINSTANCE));
    HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

    HWND label = CreateWindowExW(0, L"STATIC", L"Interval between jiggles (1-3600 seconds):",
      WS_CHILD | WS_VISIBLE | SS_LEFT, 15, 15, 290, 20, window, nullptr, instance, nullptr);
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, 15, 40, 290, 24,
      window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFrequencyEditId)), instance,
      nullptr);
    HWND ok = CreateWindowExW(0, L"BUTTON", L"OK",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 160, 80, 70, 25, window,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), instance, nullptr);
    HWND cancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 240, 80, 70, 25, window,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance, nullptr);

    for (HWND control : { label, edit, ok, cancel }) {
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }

    wchar_t current[16] = {};
    swprintf_s(current, L"%ld", SecondsFromInterval());
    SetWindowTextW(edit, current);
    SendMessageW(edit, EM_SETSEL, 0, -1);
    SetFocus(edit);
    return 0;
  }
  case WM_COMMAND:
    switch (LOWORD(wParam)) {
    case IDOK:
      ApplyFrequencyFromWindow(window);
      return 0;
    case IDCANCEL:
      DestroyWindow(window);
      return 0;
    default:
      break;
    }
    break;
  case WM_CLOSE:
    DestroyWindow(window);
    return 0;
  case WM_DESTROY:
    g_state.frequencyWindow = nullptr;
    return 0;
  default:
    break;
  }

  return DefWindowProcW(window, message, wParam, lParam);
}

void ShowFrequencyWindow() {
  if (g_state.frequencyWindow != nullptr) {
    SetForegroundWindow(g_state.frequencyWindow);
    return;
  }

  constexpr int width = 330;
  constexpr int height = 150;

  POINT cursor = {};
  GetCursorPos(&cursor);
  MONITORINFO monitorInfo = {};
  monitorInfo.cbSize = sizeof(monitorInfo);
  GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitorInfo);
  const int x = monitorInfo.rcWork.left +
    ((monitorInfo.rcWork.right - monitorInfo.rcWork.left) - width) / 2;
  const int y = monitorInfo.rcWork.top +
    ((monitorInfo.rcWork.bottom - monitorInfo.rcWork.top) - height) / 2;

  g_state.frequencyWindow = CreateWindowExW(WS_EX_DLGMODALFRAME, kFrequencyWindowClassName,
    L"MouseJiggler - Set frequency", WS_CAPTION | WS_SYSMENU | WS_POPUP | WS_VISIBLE, x, y,
    width, height, g_state.window, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (g_state.frequencyWindow == nullptr) {
    MessageBoxW(g_state.window, L"Unable to open the frequency window.", kWindowTitle,
      MB_OK | MB_ICONERROR);
  }
}

void HandleCommand(HWND window, UINT commandId) {
  if (commandId >= kCommandFrequencyPresetBase &&
    commandId - kCommandFrequencyPresetBase < std::size(kFrequencyPresetsSeconds)) {
    SetIntervalSeconds(kFrequencyPresetsSeconds[commandId - kCommandFrequencyPresetBase]);
    return;
  }

  switch (commandId) {
  case kCommandToggleEnabled:
    ToggleEnabled();
    break;
  case kCommandFrequencyCustom:
    ShowFrequencyWindow();
    break;
  case kCommandToggleCapsLockLayout:
    SetCapsLockLayoutEnabled(!g_state.capslockSwitchesLayout);
    break;
  case kCommandExit:
    DestroyWindow(window);
    break;
  default:
    break;
  }
}

// Renders an icon into a 32-bit DIB because menu items take an HBITMAP, and the
// alpha channel of the DIB is what lets the icon blend with the menu background.
// The DIB must use BI_RGB: menus ignore the alpha channel of a BI_BITFIELDS DIB
// section and would draw the transparent pixels as black.
HBITMAP CreateMenuIconBitmap(HICON icon, int size) {
  if (icon == nullptr || size <= 0) {
    return nullptr;
  }

  BITMAPINFO header = {};
  header.bmiHeader.biSize = sizeof(header.bmiHeader);
  header.bmiHeader.biWidth = size;
  header.bmiHeader.biHeight = -size;
  header.bmiHeader.biPlanes = 1;
  header.bmiHeader.biBitCount = 32;
  header.bmiHeader.biCompression = BI_RGB;

  void* bits = nullptr;
  HDC screen = GetDC(nullptr);
  HBITMAP bitmap = CreateDIBSection(screen, &header, DIB_RGB_COLORS, &bits, nullptr, 0);
  HDC memory = CreateCompatibleDC(screen);
  ReleaseDC(nullptr, screen);
  if (memory == nullptr) {
    if (bitmap != nullptr)
      DeleteObject(bitmap);
    return nullptr;
  }

  if (bitmap != nullptr)
  {
    // DrawIconEx writes straight colors plus the icon's alpha into the
    // zero-initialized surface, which is exactly what a menu bitmap needs.
    HGDIOBJ previous = SelectObject(memory, bitmap);
    DrawIconEx(memory, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);
    SelectObject(memory, previous);
    GdiFlush();
  }

  DeleteDC(memory);
  return bitmap;
}

HICON LoadMenuIcon(int resourceId, int size)
{
  return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resourceId),
    IMAGE_ICON, size, size, 0));
}

// The bitmap of an item is drawn in the check-mark column, so an item shows
// either its icon or its check mark, never both.
void SetMenuItemBitmap(HMENU menu, int position, HBITMAP bitmap) {
  if (bitmap == nullptr || position < 0)
    return;

  MENUITEMINFOW info = {};
  info.cbSize = sizeof(info);
  info.fMask = MIIM_BITMAP;
  info.hbmpItem = bitmap;
  SetMenuItemInfoW(menu, static_cast<UINT>(position), TRUE, &info);
}

void SetLastMenuItemBitmap(HMENU menu, HBITMAP bitmap) {
  SetMenuItemBitmap(menu, GetMenuItemCount(menu) - 1, bitmap);
}

void ShowContextMenu(HWND window) {
  HMENU menu = CreatePopupMenu();
  if (menu == nullptr)
    return;

  const int iconSize = GetSystemMetrics(SM_CXSMICON);
  HICON frequencyIcon = LoadMenuIcon(IDI_FREQUENCY, iconSize);
  HICON exitIcon = LoadMenuIcon(IDI_EXIT, iconSize);

  HBITMAP toggleBitmap = CreateMenuIconBitmap(CurrentTrayIcon(), iconSize);
  HBITMAP frequencyBitmap = CreateMenuIconBitmap(frequencyIcon, iconSize);
  HBITMAP exitBitmap = CreateMenuIconBitmap(exitIcon, iconSize);

  AppendMenuW(menu, MF_STRING | (g_state.enabled ? MF_CHECKED : 0), kCommandToggleEnabled,
    g_state.enabled ? L"Stop" : L"Start");
  SetLastMenuItemBitmap(menu, toggleBitmap);

  HMENU frequencyMenu = CreatePopupMenu();
  if (frequencyMenu != nullptr)
  {
    const long currentSeconds = SecondsFromInterval();
    wchar_t label[16] = {};
    for (size_t i = 0; i < std::size(kFrequencyPresetsSeconds); ++i) {
      const long presetSeconds = kFrequencyPresetsSeconds[i];
      swprintf_s(label, L"%ld s", presetSeconds);
      AppendMenuW(frequencyMenu,
        MF_STRING | (presetSeconds == currentSeconds ? MF_CHECKED : 0),
        kCommandFrequencyPresetBase + static_cast<UINT>(i), label);
    }
    AppendMenuW(frequencyMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(frequencyMenu, MF_STRING, kCommandFrequencyCustom, L"Custom...");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(frequencyMenu), L"Frequency");
    SetLastMenuItemBitmap(menu, frequencyBitmap);
  }

  AppendMenuW(menu, MF_STRING | (g_state.capslockSwitchesLayout ? MF_CHECKED : 0),
    kCommandToggleCapsLockLayout, L"CapsLock switches layout");

  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kCommandExit, L"Exit");
  SetLastMenuItemBitmap(menu, exitBitmap);

  POINT cursor = {};
  GetCursorPos(&cursor);
  SetForegroundWindow(window);
  TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, cursor.x, cursor.y, 0, window, nullptr);
  if (IsWindow(window))
    PostMessageW(window, WM_NULL, 0, 0);

  const HBITMAP bitmaps[] = { toggleBitmap, frequencyBitmap, exitBitmap };
  for (HBITMAP bitmap : bitmaps) {
    if (bitmap != nullptr)
      DeleteObject(bitmap);
  }
  DestroyMenu(menu);
  DestroyIcon(frequencyIcon);
  DestroyIcon(exitIcon);
}

LRESULT CALLBACK MainWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
  case WM_TIMER:
    // A timer message may already be queued when jiggling is disabled.
    if (wParam == kJiggleTimerId && g_state.enabled) {
      PerformJiggle();
      return 0;
    }
    break;
  case kTrayCallbackMessage:
    switch (LOWORD(lParam)) {
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU:
      ShowContextMenu(window);
      return 0;
    case WM_LBUTTONDBLCLK:
      ToggleEnabled();
      return 0;
    default:
      break;
    }
    return 0;
  case kCapsLockMessage:
    SwitchKeyboardLayout();
    return 0;
  case WM_COMMAND:
    HandleCommand(window, LOWORD(wParam));
    return 0;
  case WM_CLOSE:
    DestroyWindow(window);
    return 0;
  case WM_DESTROY:
    KillTimer(window, kJiggleTimerId);
    RemoveTrayIcon();
    DestroyTrayIcons();
    UninstallKeyboardHook();
    PostQuitMessage(0);
    return 0;
  default:
    if (message != 0 && message == g_state.taskbarCreatedMessage) {
      AddTrayIcon();
      return 0;
    }
    break;
  }

  return DefWindowProcW(window, message, wParam, lParam);
}

BOOL WINAPI ConsoleCtrlHandler(DWORD controlType) {
  switch (controlType) {
  case CTRL_C_EVENT:
  case CTRL_BREAK_EVENT:
  case CTRL_CLOSE_EVENT:
  case CTRL_SHUTDOWN_EVENT:
    if (g_state.window == nullptr)
      return FALSE;
    // Let the message loop tear down the icon and exit cleanly.
    PostMessageW(g_state.window, WM_CLOSE, 0, 0);
    return TRUE;
  default:
    return FALSE;
  }
}

void RedirectStreamToConsole(FILE* stream, DWORD standardHandle, bool consoleAttached) {
  const DWORD type = GetFileType(GetStdHandle(standardHandle));
  if (type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE || !consoleAttached)
    return;

  FILE* reopened = nullptr;
  freopen_s(&reopened, "CONOUT$", "w", stream);
}

// The app lives in the notification area and is built as a GUI subsystem
// executable, so it never opens a console window of its own. When it is started
// from a console, attach to that console so the command line output stays visible.
void AttachToParentConsole() {
  const bool consoleAttached = AttachConsole(ATTACH_PARENT_PROCESS) != 0;

  RedirectStreamToConsole(stdout, STD_OUTPUT_HANDLE, consoleAttached);
  RedirectStreamToConsole(stderr, STD_ERROR_HANDLE, consoleAttached);
}

ParseResult ParseArguments(int argc, char* argv[], JigglerOptions& options, std::string& errorMessage) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument = argv[i];
    if (argument == "-h" || argument == "--help" || argument == "/?")
      return ParseResult::HelpRequested;

    if (argument == "-v" || argument == "--verbose") {
      options.verbose = true;
      continue;
    }

    if (argument == "--capslock-layout") {
      options.capslockSwitchesLayout = true;
      continue;
    }

    const bool isInterval = argument == "-i" || argument == "--interval";
    const bool isDistance = argument == "-d" || argument == "--distance";
    if (!isInterval && !isDistance) {
      errorMessage = "Unknown argument: " + std::string(argument);
      return ParseResult::Error;
    }

    if (i + 1 >= argc) {
      errorMessage = "Missing value for " + std::string(argument);
      return ParseResult::Error;
    }

    const std::string_view valueText = argv[++i];
    long value = 0;
    if (isInterval) {
      if (!TryParseLong(valueText, kMinIntervalSeconds, kMaxIntervalSeconds, value)) {
        errorMessage = "Invalid interval '" + std::string(valueText) + "': expected whole seconds from 1 to 3600.";
        return ParseResult::Error;
      }
      options.interval = std::chrono::seconds(value);
    }
    else {
      if (!TryParseLong(valueText, kMinDistancePixels, kMaxDistancePixels, value)) {
        errorMessage = "Invalid distance '" + std::string(valueText) + "': expected pixels from 1 to 1000.";
        return ParseResult::Error;
      }
      options.distancePixels = static_cast<int>(value);
    }
  }

  return ParseResult::Ok;
}

int RunJiggler(JigglerOptions options) {
  g_state.options = options;
  g_state.step = options.distancePixels;
  g_state.capslockSwitchesLayout = options.capslockSwitchesLayout;

  HINSTANCE instance = GetModuleHandleW(nullptr);

  WNDCLASSEXW windowClass = {};
  windowClass.cbSize = sizeof(windowClass);
  windowClass.lpfnWndProc = MainWindowProc;
  windowClass.hInstance = instance;
  windowClass.lpszClassName = kMainWindowClassName;
  if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    std::cerr << "Error: unable to register the main window class (error " << GetLastError()
          << ")." << std::endl;
    return 4;
  }

  WNDCLASSEXW frequencyClass = {};
  frequencyClass.cbSize = sizeof(frequencyClass);
  frequencyClass.lpfnWndProc = FrequencyWindowProc;
  frequencyClass.hInstance = instance;
  frequencyClass.lpszClassName = kFrequencyWindowClassName;
  if (RegisterClassExW(&frequencyClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    std::cerr << "Error: unable to register the frequency window class (error "
          << GetLastError() << ")." << std::endl;
    return 4;
  }

  // Hidden top-level window that owns the notification-area icon and the timer.
  g_state.window = CreateWindowExW(0, kMainWindowClassName, kWindowTitle, WS_OVERLAPPED, 0, 0,
    0, 0, nullptr, nullptr, instance, nullptr);
  if (g_state.window == nullptr) {
    std::cerr << "Error: unable to create the application window (error " << GetLastError()
          << ")." << std::endl;
    return 4;
  }

  LoadTrayIcons();
  g_state.taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");
  AddTrayIcon();
  SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);
  if (options.capslockSwitchesLayout)
    InstallKeyboardHook();

  std::cout << "MouseJiggler: moving the pointer " << options.distancePixels << " px every "
        << std::chrono::duration<double>(options.interval).count()
        << " s. Right-click the notification area icon for options. Press Ctrl+C to stop."
        << std::endl;

  PerformJiggle();
  RestartTimer();

  MSG message = {};
  BOOL result = 0;
  while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
    if (g_state.frequencyWindow != nullptr && IsDialogMessageW(g_state.frequencyWindow, &message) != 0)
      continue;

    TranslateMessage(&message);
    DispatchMessageW(&message);
  }

  return result == -1 ? 4 : 0;
}

int main(int argc, char* argv[]) {
  AttachToParentConsole();

  JigglerOptions options;
  std::string errorMessage;

  switch (ParseArguments(argc, argv, options, errorMessage)) {
  case ParseResult::HelpRequested:
    PrintUsage();
    return 0;
  case ParseResult::Error:
    std::cerr << errorMessage << std::endl << std::endl;
    PrintUsage();
    return 2;
  case ParseResult::Ok:
    break;
  }

  SingleInstanceGuard instanceGuard;
  switch (instanceGuard.Acquire()) {
  case SingleInstanceGuard::Result::Acquired:
    break;
  case SingleInstanceGuard::Result::AlreadyRunning:
    std::cerr << "MouseJiggler is already running. Exiting." << std::endl;
    return 0;
  case SingleInstanceGuard::Result::Failed:
    std::cerr << "Error: unable to create the single-instance mutex (error "
          << instanceGuard.ErrorCode() << ")." << std::endl;
    return 3;
  }

  return RunJiggler(options);
}
