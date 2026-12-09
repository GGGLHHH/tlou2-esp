// tlou2_inject.exe：把 tlou2_hook.dll 装进游戏 / 让它卸掉。开发用的小工具，成品里会并进主程序。
// 用法：tlou2_inject load [dll 路径]   # 不给路径就用自己旁边的 tlou2_hook.dll
//       tlou2_inject unload
//       tlou2_inject status
#include <windows.h>

#include <tlhelp32.h>

#include <cstdio>
#include <string>

namespace {

constexpr wchar_t kUnloadEvent[] = L"Local\\tlou2_hook_unload";

DWORD FindGame()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (_wcsicmp(pe.szExeFile, L"tlou-ii.exe") == 0)
            pid = pe.th32ProcessID;
    CloseHandle(snap);
    return pid;
}

bool Loaded()
{
    if (HANDLE e = OpenEventW(SYNCHRONIZE, FALSE, kUnloadEvent)) {
        CloseHandle(e);
        return true;
    }
    return false;
}

int Load(const std::wstring& dll)
{
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        wprintf(L"找不到 %s\n", dll.c_str());
        return 2;
    }
    if (Loaded()) {
        wprintf(L"已经装着了\n");
        return 0;
    }
    const DWORD pid = FindGame();
    if (!pid) {
        wprintf(L"游戏没在运行\n");
        return 3;
    }
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!proc) {
        wprintf(L"打不开游戏进程（%lu）\n", GetLastError());
        return 4;
    }
    int rc = 5;
    const size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
    if (void* remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) {
        if (WriteProcessMemory(proc, remote, dll.c_str(), bytes, nullptr)) {
            auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
            if (HANDLE t = CreateRemoteThread(proc, nullptr, 0, loadLibrary, remote, 0, nullptr)) {
                WaitForSingleObject(t, 10000);
                DWORD code = 0;
                GetExitCodeThread(t, &code);
                CloseHandle(t);
                rc = code ? 0 : 6;
            }
        }
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    }
    CloseHandle(proc);
    if (rc == 0) {
        for (int i = 0; i < 30 && !Loaded(); ++i)
            Sleep(100);
        wprintf(Loaded() ? L"装进去了（pid %lu）\n" : L"DLL 加载了，但钩子没挂上，看 tlou2_hook.log\n", pid);
    } else {
        wprintf(L"没装进去（步骤 %d，错误 %lu）\n", rc, GetLastError());
    }
    return rc;
}

int Unload()
{
    HANDLE e = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, kUnloadEvent);
    if (!e) {
        wprintf(L"没装着\n");
        return 0;
    }
    SetEvent(e);
    CloseHandle(e);
    for (int i = 0; i < 100 && Loaded(); ++i)
        Sleep(100);
    wprintf(Loaded() ? L"让它卸了，但 10 秒还没卸完，看 tlou2_hook.log\n" : L"卸掉了\n");
    return Loaded() ? 7 : 0;
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    _wsetlocale(0, L".UTF8");
    const std::wstring cmd = argc > 1 ? argv[1] : L"status";
    if (cmd == L"load") {
        std::wstring dll;
        if (argc > 2) {
            dll = argv[2];
        } else {
            wchar_t self[MAX_PATH];
            GetModuleFileNameW(nullptr, self, MAX_PATH);
            dll = self;
            dll = dll.substr(0, dll.find_last_of(L"\\/") + 1) + L"tlou2_hook.dll";
        }
        return Load(dll);
    }
    if (cmd == L"unload")
        return Unload();
    wprintf(Loaded() ? L"装着\n" : L"没装\n");
    return 0;
}
