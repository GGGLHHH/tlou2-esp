#include "process.h"

#include <tlhelp32.h>

namespace {

DWORD FindPid(const std::wstring& exeName)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;

    PROCESSENTRY32W entry{ sizeof(entry) };
    DWORD pid = 0;
    for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry)) {
        if (_wcsicmp(entry.szExeFile, exeName.c_str()) == 0) {
            pid = entry.th32ProcessID;
            break;
        }
    }
    CloseHandle(snap);
    return pid;
}

uintptr_t FindModuleBase(DWORD pid, const std::wstring& moduleName, size_t& size)
{
    // 进程刚启动时模块表可能还没建好，失败了下一轮再试
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;

    MODULEENTRY32W entry{ sizeof(entry) };
    uintptr_t base = 0;
    for (BOOL ok = Module32FirstW(snap, &entry); ok; ok = Module32NextW(snap, &entry)) {
        if (_wcsicmp(entry.szModule, moduleName.c_str()) == 0) {
            base = reinterpret_cast<uintptr_t>(entry.modBaseAddr);
            size = entry.modBaseSize;
            break;
        }
    }
    CloseHandle(snap);
    return base;
}

struct WindowSearch {
    DWORD pid;
    HWND found;
    LONG foundArea;
};

// 进程名下可能不止一个顶层窗口（崩溃上报、输入法等），取面积最大的那个
BOOL CALLBACK FindMainWindowProc(HWND hwnd, LPARAM lParam)
{
    auto* search = reinterpret_cast<WindowSearch*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER))
        return TRUE;

    RECT rect;
    GetWindowRect(hwnd, &rect);
    const LONG area = (rect.right - rect.left) * (rect.bottom - rect.top);
    if (area > search->foundArea) {
        search->found = hwnd;
        search->foundArea = area;
    }
    return TRUE;
}

} // namespace

bool GameProcess::Attach(const std::wstring& exeName)
{
    Detach();

    DWORD pid = FindPid(exeName);
    if (!pid)
        return false;

    size_t size = 0;
    uintptr_t base = FindModuleBase(pid, exeName, size);
    if (!base)
        return false;

    // SYNCHRONIZE 用来判断进程是否已退出；QUERY_INFORMATION 用来枚举内存区域（游戏更新后重新定位全局量）
    HANDLE handle = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!handle)
        return false;

    handle_ = handle;
    pid_ = pid;
    base_ = base;
    moduleSize_ = size;
    RefreshWindow();
    return true;
}

void GameProcess::Detach()
{
    if (writeHandle_)
        CloseHandle(writeHandle_);
    writeHandle_ = nullptr;
    if (handle_)
        CloseHandle(handle_);
    handle_ = nullptr;
    pid_ = 0;
    base_ = 0;
    moduleSize_ = 0;
    hwnd_ = nullptr;
}

bool GameProcess::IsAlive() const
{
    return handle_ && WaitForSingleObject(handle_, 0) == WAIT_TIMEOUT;
}

void GameProcess::RefreshWindow()
{
    if (!pid_) {
        hwnd_ = nullptr;
        return;
    }

    // 每次都重新找，不缓存：窗口可能晚出现，也可能先选到了别的窗口
    WindowSearch search{ pid_, nullptr, 0 };
    EnumWindows(FindMainWindowProc, reinterpret_cast<LPARAM>(&search));
    hwnd_ = search.found;
}

bool GameProcess::ReadRaw(uintptr_t addr, void* out, size_t size) const
{
    SIZE_T read = 0;
    return handle_ && ReadProcessMemory(handle_, reinterpret_cast<LPCVOID>(addr), out, size, &read) && read == size;
}

bool GameProcess::EnableWrite()
{
    if (writeHandle_)
        return true;
    if (!pid_)
        return false;
    writeHandle_ = OpenProcess(PROCESS_VM_WRITE | PROCESS_VM_OPERATION, FALSE, pid_);
    return writeHandle_ != nullptr;
}

bool GameProcess::PatchCode(uintptr_t addr, const void* data, size_t size) const
{
    if (!writeHandle_)
        return false;
    DWORD old = 0;
    if (!VirtualProtectEx(writeHandle_, reinterpret_cast<LPVOID>(addr), size, PAGE_EXECUTE_READWRITE, &old))
        return false;
    SIZE_T written = 0;
    const bool ok = WriteProcessMemory(writeHandle_, reinterpret_cast<LPVOID>(addr), data, size, &written) && written == size;
    DWORD ignored = 0;
    VirtualProtectEx(writeHandle_, reinterpret_cast<LPVOID>(addr), size, old, &ignored);
    FlushInstructionCache(writeHandle_, reinterpret_cast<LPCVOID>(addr), size);
    return ok;
}

bool GameProcess::WriteRaw(uintptr_t addr, const void* data, size_t size) const
{
    SIZE_T written = 0;
    return writeHandle_ && WriteProcessMemory(writeHandle_, reinterpret_cast<LPVOID>(addr), data, size, &written) && written == size;
}