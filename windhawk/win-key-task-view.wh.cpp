// ==WindhawkMod==
// @id              win-key-task-view
// @name            Win Key Opens Window Switcher
// @description     Tap the Windows key for an Alt+Tab view that stays open, double-tap it for Start; clicking the left side of the taskbar opens the view too
// @version         1.5.0
// @author          local
// @include         explorer.exe
// @architecture    x86-64
// ==/WindhawkMod==

// ==WindhawkModReadme==
/*
# Win Key Opens Window Switcher

Tap the Windows key alone to open the Alt+Tab view. It stays open without
holding a key (same as Ctrl+Alt+Tab): click a window, or use the arrow keys or
the mouse wheel and then Enter or a right click. Tap the Windows key again or
press Esc to close it.

Double-tap it quickly to open Start; while Start is open, one tap closes it.
Combinations such as Win+D, Win+E and Win+L keep working as usual.

Start is also available from its taskbar button or with Ctrl+Esc.

Clicking the left side of the taskbar opens or closes the same view. This is
meant for a taskbar without app buttons there, such as the TaskbarToStatusbar
theme of Windows 11 Taskbar Styler; turn it off in the settings otherwise.

While UniKey is running, Win+Space switches it between Vietnamese and English by
pressing Ctrl+Shift, so keep Ctrl+Shift as the switch key in UniKey. Without
UniKey, Win+Space switches the Windows keyboard layout as usual.

While a window running as administrator is focused, Windows hides key presses
from this mod, so the Windows key opens Start as usual there.
*/
// ==/WindhawkModReadme==

// ==WindhawkModSettings==
/*
- leftTaskbarClick: true
  $name: Click the left side of the taskbar to open the view
  $description: >-
    Takes over all left clicks there, including the Start button and any app
    buttons. Turn it off when using a normal taskbar.
- winSpaceUniKey: true
  $name: Win+Space switches UniKey between Vietnamese and English
  $description: >-
    Needs Ctrl+Shift as the switch key in UniKey. Replaces the Windows keyboard
    layout switch while UniKey is running.
*/
// ==/WindhawkModSettings==

#include <windows.h>

// Marks the input sent by this mod so that the hook ignores it.
static const ULONG_PTR kInputTag = 0x57544B56;
static const UINT kMsgToggleSwitcher = WM_APP + 1;
static const UINT kMsgPressInSwitcher = WM_APP + 2;
static const UINT kMsgSwitchUniKey = WM_APP + 3;

// An unassigned key pressed while Win is down stops the release from opening
// Start.
static const WORD kMaskKey = 0xE8;

// Longest time between two releases that still counts as a double tap.
static const DWORD kDoubleTapMs = 400;

static HANDLE g_stopEvent;
static HANDLE g_thread;
static DWORD g_threadId;

// Used only on the hook thread.
static DWORD g_heldWinKey;  // 0 when no Windows key is held
static bool g_usedInCombo;
static bool g_switcherWasOpen;
static bool g_awaitingSecondTap;
static DWORD g_lastTapTime;
static HWND g_previousWindow;  // had focus before the view opened
static UINT_PTR g_watchTimer;
static int g_watchTicks;
static int g_hiddenTicks;
static int g_elsewhereTicks;
static bool g_seenOpen;
static bool g_winSpaceEnabled;
static bool g_spaceHeld;  // a Space press was taken for UniKey
static bool g_leftClickEnabled;
static bool g_leftClickHeld;  // a press on the taskbar's left side was taken
static bool g_rightClickHeld;  // a right press was taken while the view was open
static int g_wheelDelta;      // wheel movement not yet turned into a step

static bool IsDown(int vk)
{
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

static bool IsWinDown()
{
    return IsDown(VK_LWIN) || IsDown(VK_RWIN);
}

static bool IsForegroundClass(PCWSTR className)
{
    wchar_t name[64] = L"";
    GetClassNameW(GetForegroundWindow(), name, ARRAYSIZE(name));
    return lstrcmpW(name, className) == 0;
}

// Start and Search are CoreWindows; let the Windows key close them as usual.
static bool IsStartOpen()
{
    return IsForegroundClass(L"Windows.UI.Core.CoreWindow");
}

// The Alt+Tab view and Task View share this class. Esc closes either one.
static bool IsSwitcherFocused()
{
    return IsForegroundClass(L"XamlExplorerHostIslandWindow");
}

// Once closed, the Alt+Tab view is hidden but can still have the focus.
static bool IsSwitcherOpen()
{
    return IsSwitcherFocused() && IsWindowVisible(GetForegroundWindow());
}

static void StopWatching()
{
    if (g_watchTimer)
        KillTimer(nullptr, g_watchTimer);
    g_watchTimer = 0;
}

// Windows leaves the focus on the hidden view when it is closed without
// picking a window, so typing goes nowhere. Give the focus back.
static void CALLBACK WatchSwitcher(HWND, UINT, UINT_PTR, DWORD)
{
    if (g_heldWinKey)
        return;

    if (IsSwitcherOpen())
    {
        g_seenOpen = true;
        g_hiddenTicks = 0;
        g_elsewhereTicks = 0;
        return;
    }
    if (!g_seenOpen)
    {
        if (++g_watchTicks > 40)
            StopWatching();
        return;
    }
    if (!IsSwitcherFocused())
    {
        // While the view closes, the focus can pass through no window or
        // another one and then land on the hidden view, so wait until it
        // settles before calling it done.
        if (++g_elsewhereTicks > 10)
            StopWatching();
        return;
    }
    g_elsewhereTicks = 0;
    if (++g_hiddenTicks < 2)
        return;

    // The timer keeps running until the focus has really moved, because
    // Windows sometimes ignores the first attempt.
    if (g_hiddenTicks > 20 || !IsWindowVisible(g_previousWindow))
    {
        Wh_Log(L"Could not restore the focus");
        StopWatching();
    }
    else
    {
        // Windows only lets the process behind the latest input change the
        // foreground window; this empty mouse event qualifies us.
        INPUT input = {};
        input.type = INPUT_MOUSE;
        input.mi.dwExtraInfo = kInputTag;
        SendInput(1, &input, sizeof(INPUT));
        SetForegroundWindow(g_previousWindow);
    }
}

static void StartWatching()
{
    StopWatching();
    if (!IsSwitcherFocused())
        g_previousWindow = GetForegroundWindow();
    g_watchTicks = 0;
    g_hiddenTicks = 0;
    g_elsewhereTicks = 0;
    g_seenOpen = false;
    g_wheelDelta = 0;
    g_watchTimer = SetTimer(nullptr, 0, 50, WatchSwitcher);
}

static LRESULT CALLBACK KeyboardProc(int code, WPARAM wParam, LPARAM lParam)
{
    const auto* key = (const KBDLLHOOKSTRUCT*)lParam;
    if (code != HC_ACTION || key->dwExtraInfo == kInputTag)
        return CallNextHookEx(nullptr, code, wParam, lParam);

    const bool isUp = (key->flags & LLKHF_UP) != 0;
    const bool isWin = key->vkCode == VK_LWIN || key->vkCode == VK_RWIN;

    if (!isWin)
    {
        if (!isUp)
        {
            g_usedInCombo = true;
            g_awaitingSecondTap = false;
        }
        if (key->vkCode == VK_SPACE)
        {
            if (isUp)
            {
                const bool taken = g_spaceHeld;
                g_spaceHeld = false;
                if (taken)
                    return 1;
            }
            else if (g_spaceHeld && IsWinDown())
            {
                return 1;  // auto-repeat
            }
            else
            {
                g_spaceHeld =
                    g_winSpaceEnabled && IsWinDown() && !IsDown(VK_CONTROL) &&
                    !IsDown(VK_SHIFT) && !IsDown(VK_MENU) &&
                    FindWindowW(L"UniKey MainWnd", nullptr) &&
                    PostThreadMessageW(g_threadId, kMsgSwitchUniKey, 0, 0);
                if (g_spaceHeld)
                    return 1;
            }
        }
    }
    else if (!isUp)
    {
        // The key state is updated after the hook runs, so a key that already
        // reads as down is auto-repeating. Checking this instead of our own
        // state also recovers from a release we never saw (e.g. after Win+L).
        if (!IsDown(key->vkCode))
        {
            const bool otherWinHeld =
                IsDown(key->vkCode == VK_LWIN ? VK_RWIN : VK_LWIN);
            g_usedInCombo = otherWinHeld || IsDown(VK_CONTROL) ||
                            IsDown(VK_SHIFT) || IsDown(VK_MENU);
            g_heldWinKey = key->vkCode;
            // Checked on press, in case the press itself closes the view.
            g_switcherWasOpen = IsSwitcherOpen();
        }
    }
    else
    {
        const bool tapped = g_heldWinKey == key->vkCode && !g_usedInCombo;
        g_heldWinKey = 0;

        // On a double tap, or with Start open, let Windows handle the release.
        const bool doubleTap = tapped && g_awaitingSecondTap &&
                               key->time - g_lastTapTime <= kDoubleTapMs;
        const bool native = doubleTap || (tapped && IsStartOpen());
        g_awaitingSecondTap = tapped && !native;
        g_lastTapTime = key->time;
        if (native)
            StopWatching();  // Start is about to take the focus

        // Hold back the release; ToggleSwitcher sends it once Start can no
        // longer open from it.
        if (tapped && !native &&
            PostThreadMessageW(g_threadId, kMsgToggleSwitcher, key->vkCode,
                               g_switcherWasOpen))
            return 1;
    }

    return CallNextHookEx(nullptr, code, wParam, lParam);
}

// The left half of a taskbar, minus the middle where the clock area is.
static bool IsLeftTaskbarSide(POINT pt)
{
    HWND taskbar = GetAncestor(WindowFromPoint(pt), GA_ROOT);
    wchar_t name[32] = L"";
    GetClassNameW(taskbar, name, ARRAYSIZE(name));
    if (lstrcmpW(name, L"Shell_TrayWnd") != 0 &&
        lstrcmpW(name, L"Shell_SecondaryTrayWnd") != 0)
        return false;

    RECT rect;
    if (!GetWindowRect(taskbar, &rect))
        return false;
    const int middle = MulDiv(200, GetDpiForWindow(taskbar), 96);
    return pt.x < (rect.left + rect.right) / 2 - middle;
}

static LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam)
{
    // Every mouse move passes through here, so leave right away for those.
    // The timer only runs for a view this mod opened, so scrolling in Task
    // View is left alone.
    if (code == HC_ACTION && wParam == WM_MOUSEWHEEL && g_watchTimer &&
        IsSwitcherOpen())
    {
        // Touchpads and smooth wheels send many small movements; add them up
        // to whole notches.
        const auto* mouse = (const MSLLHOOKSTRUCT*)lParam;
        g_wheelDelta += (short)HIWORD(mouse->mouseData);
        const int steps = g_wheelDelta / WHEEL_DELTA;
        g_wheelDelta %= WHEEL_DELTA;
        // Scrolling down goes to the next window, up to the previous one.
        if (steps)
            PostThreadMessageW(g_threadId, kMsgPressInSwitcher,
                               steps < 0 ? VK_RIGHT : VK_LEFT, abs(steps));
        return 1;
    }
    if (code == HC_ACTION && wParam == WM_RBUTTONDOWN)
    {
        g_rightClickHeld = g_watchTimer && IsSwitcherOpen();
        if (g_rightClickHeld)
            return 1;
    }
    if (code == HC_ACTION && wParam == WM_RBUTTONUP && g_rightClickHeld)
    {
        // Acting on the release keeps it from reaching the picked window.
        g_rightClickHeld = false;
        PostThreadMessageW(g_threadId, kMsgPressInSwitcher, VK_RETURN, 1);
        return 1;
    }
    if (code == HC_ACTION && g_leftClickEnabled &&
        (wParam == WM_LBUTTONDOWN || wParam == WM_LBUTTONUP))
    {
        const auto* mouse = (const MSLLHOOKSTRUCT*)lParam;
        if (wParam == WM_LBUTTONDOWN)
        {
            g_leftClickHeld = IsLeftTaskbarSide(mouse->pt);
            if (g_leftClickHeld)
            {
                g_switcherWasOpen = IsSwitcherOpen();
                return 1;
            }
        }
        else if (g_leftClickHeld)
        {
            g_leftClickHeld = false;
            if (IsLeftTaskbarSide(mouse->pt))
                PostThreadMessageW(g_threadId, kMsgToggleSwitcher, 0,
                                   g_switcherWasOpen);
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

static INPUT MakeKey(WORD vk, bool up)
{
    INPUT input = {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    input.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    if (vk == VK_LWIN || vk == VK_RWIN || vk == VK_LEFT || vk == VK_RIGHT)
        input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    input.ki.dwExtraInfo = kInputTag;
    return input;
}

// winKey is the held-back Windows key, or 0 when a click asked for this.
static void ToggleSwitcher(WORD winKey, bool close)
{

    if (!close)
        StartWatching();

    INPUT inputs[9] = {};
    UINT count = 0;
    if (winKey)
    {
        inputs[count++] = MakeKey(kMaskKey, false);
        inputs[count++] = MakeKey(kMaskKey, true);
        inputs[count++] = MakeKey(winKey, true);
    }
    if (close)
    {
        inputs[count++] = MakeKey(VK_ESCAPE, false);
        inputs[count++] = MakeKey(VK_ESCAPE, true);
    }
    else
    {
        // Ctrl+Alt+Tab is the Alt+Tab view that stays open.
        inputs[count++] = MakeKey(VK_CONTROL, false);
        inputs[count++] = MakeKey(VK_MENU, false);
        inputs[count++] = MakeKey(VK_TAB, false);
        inputs[count++] = MakeKey(VK_TAB, true);
        inputs[count++] = MakeKey(VK_MENU, true);
        inputs[count++] = MakeKey(VK_CONTROL, true);
    }

    if (SendInput(count, inputs, sizeof(INPUT)) != count)
    {
        // Never leave a modifier stuck down.
        Wh_Log(L"SendInput failed: %u", GetLastError());
        INPUT release[] = {MakeKey(VK_MENU, true), MakeKey(VK_CONTROL, true),
                           MakeKey(winKey, true)};
        SendInput(winKey ? 3 : 2, release, sizeof(INPUT));
    }
}

static void SwitchUniKey()
{
    INPUT inputs[] = {MakeKey(kMaskKey, false),   MakeKey(kMaskKey, true),
                      MakeKey(VK_LCONTROL, false), MakeKey(VK_LSHIFT, false),
                      MakeKey(VK_LSHIFT, true),    MakeKey(VK_LCONTROL, true)};
    if (SendInput(ARRAYSIZE(inputs), inputs, sizeof(INPUT)) !=
        ARRAYSIZE(inputs))
    {
        // Never leave a modifier stuck down.
        Wh_Log(L"SendInput failed: %u", GetLastError());
        SendInput(2, &inputs[4], sizeof(INPUT));
    }
}

static void PressInSwitcher(WORD vk, int times)
{
    // The view may have closed since the mouse was used; the keys would then
    // go to a normal window.
    if (!IsSwitcherOpen())
        return;

    INPUT inputs[] = {MakeKey(vk, false), MakeKey(vk, true)};
    for (int i = 0; i < times; i++)
        SendInput(2, inputs, sizeof(INPUT));
}

static DWORD WINAPI HookThread(void*)
{
    g_threadId = GetCurrentThreadId();

    // Mouse hook coordinates and window sizes must use the same units.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Several explorer.exe processes can run at once; only one may own the
    // hook. The others wait here and take over if the owner exits.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\WinKeyTaskViewMod");
    if (!mutex)
        return 1;

    HANDLE waits[] = {g_stopEvent, mutex};
    const DWORD result = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    if (result != WAIT_OBJECT_0 + 1 && result != WAIT_ABANDONED_0 + 1)
    {
        CloseHandle(mutex);
        return 0;
    }

    g_winSpaceEnabled = Wh_GetIntSetting(L"winSpaceUniKey") != 0;
    HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc,
                                   GetModuleHandleW(nullptr), 0);
    Wh_Log(L"Keyboard hook: %s", hook ? L"OK" : L"FAILED");

    g_leftClickEnabled = Wh_GetIntSetting(L"leftTaskbarClick") != 0;
    HHOOK mouseHook = nullptr;
    if (hook)
    {
        mouseHook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc,
                                      GetModuleHandleW(nullptr), 0);
        Wh_Log(L"Mouse hook: %s", mouseHook ? L"OK" : L"FAILED");
    }

    bool running = hook != nullptr;
    while (running)
    {
        const DWORD wait = MsgWaitForMultipleObjects(1, &g_stopEvent, FALSE,
                                                     INFINITE, QS_ALLINPUT);
        if (wait != WAIT_OBJECT_0 + 1)
            running = false;

        // Drain the queue even when stopping, so a held-back release is sent.
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.hwnd == nullptr && msg.message == kMsgToggleSwitcher)
                ToggleSwitcher((WORD)msg.wParam, msg.lParam != 0);
            else if (msg.hwnd == nullptr && msg.message == kMsgPressInSwitcher)
                PressInSwitcher((WORD)msg.wParam, (int)msg.lParam);
            else if (msg.hwnd == nullptr && msg.message == kMsgSwitchUniKey)
                SwitchUniKey();
            else
                DispatchMessageW(&msg);
        }
    }

    StopWatching();
    if (mouseHook)
        UnhookWindowsHookEx(mouseHook);
    if (hook)
        UnhookWindowsHookEx(hook);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}

BOOL Wh_ModInit(void)
{
    Wh_Log(L"Init");

    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stopEvent)
        return FALSE;

    g_thread = CreateThread(nullptr, 0, HookThread, nullptr, 0, nullptr);
    if (!g_thread)
    {
        CloseHandle(g_stopEvent);
        return FALSE;
    }
    return TRUE;
}

void Wh_ModUninit(void)
{
    // The thread runs code from this module, so it must end before unload.
    SetEvent(g_stopEvent);
    WaitForSingleObject(g_thread, INFINITE);
    CloseHandle(g_thread);
    CloseHandle(g_stopEvent);
}

BOOL Wh_ModSettingsChanged(BOOL* bReload)
{
    *bReload = TRUE;
    return TRUE;
}
