#include "hook_link.h"

#include <cstdio>

#include "hook_res.h"

namespace hooklink {
namespace {

bool EventExists()
{
    if (HANDLE e = OpenEventW(SYNCHRONIZE, FALSE, magicipc::kUnloadEvent)) {
        CloseHandle(e);
        return true;
    }
    return false;
}

void SignalUnload()
{
    if (HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, magicipc::kUnloadEvent)) {
        SetEvent(e);
        CloseHandle(e);
    }
}

// 把程序里带着的 DLL 写到 %LOCALAPPDATA%\tlou2_esp\ 下。文件名带内容的哈希：
// 旧版本的 DLL 可能还被游戏占着，换了内容就换个名字，不去覆盖它
std::wstring ExtractDll(std::string& why)
{
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_HOOK_DLL), MAKEINTRESOURCEW(10)) /* RT_RCDATA */;
    HGLOBAL h = res ? LoadResource(nullptr, res) : nullptr;
    const void* data = h ? LockResource(h) : nullptr;
    const DWORD size = res ? SizeofResource(nullptr, res) : 0;
    if (!data || !size) {
        why = "程序里没带 DLL";
        return {};
    }
    uint32_t hash = 2166136261u;
    for (DWORD i = 0; i < size; ++i)
        hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 16777619u;
    wchar_t dir[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!n || n >= MAX_PATH - 64) {
        why = "找不到 LOCALAPPDATA";
        return {};
    }
    std::wstring path = std::wstring(dir) + L"\\tlou2_esp";
    CreateDirectoryW(path.c_str(), nullptr);
    wchar_t name[64];
    swprintf_s(name, L"\\tlou2_hook_%08x.dll", hash);
    path += name;
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeHigh == 0 && fa.nFileSizeLow == size)
        return path;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        why = "DLL 写不到 " + std::to_string(GetLastError());
        return {};
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(f, data, size, &written, nullptr);
    CloseHandle(f);
    if (!ok || written != size) {
        DeleteFileW(path.c_str());
        why = "DLL 没写完整";
        return {};
    }
    return path;
}

} // namespace

bool Link::Inject(DWORD pid, std::string& why)
{
    const std::wstring dll = ExtractDll(why);
    if (dll.empty())
        return false;
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!proc) {
        why = "打不开游戏进程 " + std::to_string(GetLastError());
        return false;
    }
    bool ok = false;
    const size_t bytes = (dll.size() + 1) * sizeof(wchar_t);
    if (void* remote = VirtualAllocEx(proc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) {
        if (WriteProcessMemory(proc, remote, dll.c_str(), bytes, nullptr)) {
            auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
            if (HANDLE t = CreateRemoteThread(proc, nullptr, 0, loadLibrary, remote, 0, nullptr)) {
                if (WaitForSingleObject(t, 5000) == WAIT_OBJECT_0) {
                    DWORD code = 0;
                    GetExitCodeThread(t, &code);
                    ok = code != 0;
                    if (!ok)
                        why = "游戏里 LoadLibrary 失败";
                    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
                } else {
                    why = "LoadLibrary 5 秒没返回"; // 远程线程还在用这块内存，不释放
                }
                CloseHandle(t);
            } else {
                why = "建不了远程线程 " + std::to_string(GetLastError());
                VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
            }
        } else {
            why = "写不进路径 " + std::to_string(GetLastError());
            VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        }
    } else {
        why = "游戏里分不到内存 " + std::to_string(GetLastError());
    }
    CloseHandle(proc);
    return ok;
}

void Link::Close()
{
    if (sh_)
        UnmapViewOfFile(sh_);
    if (map_)
        CloseHandle(map_);
    sh_ = nullptr;
    map_ = nullptr;
}

void Link::Reset()
{
    Close();
    pid_ = 0;
    lastTry_ = firstSeenEvent_ = 0;
    injects_ = 0;
    reportedReady_ = false;
}

void Link::Unload()
{
    if (sh_) {
        magicipc::Publish(sh_, magicipc::Request{});
        if (sh_->dllState == 1)
            SignalUnload();
    }
    Close();
}

magicipc::Shared* Link::Ensure(DWORD pid, std::vector<std::string>& events)
{
    if (pid != pid_) {
        Reset();
        pid_ = pid;
    }
    if (sh_ && sh_->dllState == 1)
        return sh_;
    const ULONGLONG now = GetTickCount64();
    if (lastTry_ && now - lastTry_ < 2000)
        return nullptr;
    lastTry_ = now;
    Close();
    // 1. 已经装着、钩子挂好了：连上共享内存就行
    if ((map_ = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, magicipc::kMapName)) != nullptr)
        sh_ = static_cast<magicipc::Shared*>(MapViewOfFile(map_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(magicipc::Shared)));
    if (sh_ && sh_->magic == magicipc::kMagic && sh_->version == magicipc::kVersion && sh_->dllState == 1) {
        if (!reportedReady_) {
            reportedReady_ = true;
            char buf[160];
            snprintf(buf, sizeof(buf), "游戏线程钩子：连上了（换了 %d 个槽）", sh_->patchedSlots);
            events.emplace_back(buf);
        }
        return sh_;
    }
    const bool stale = sh_ && (sh_->magic != magicipc::kMagic || sh_->version != magicipc::kVersion);
    Close();
    // 2. 里面有一份，但版本不对 / 是以前的记录版 / 一直没挂好：让它卸掉，下一轮再装新的
    if (EventExists()) {
        if (!firstSeenEvent_)
            firstSeenEvent_ = now;
        if (stale || now - firstSeenEvent_ > 4000) {
            SignalUnload();
            events.emplace_back(stale ? "游戏线程钩子：游戏里是旧版本的 DLL，让它卸掉" : "游戏线程钩子：游戏里的 DLL 一直没挂好，让它卸掉");
            firstSeenEvent_ = 0;
        }
        return nullptr;
    }
    firstSeenEvent_ = 0;
    // 3. 没装：装进去（每个游戏进程最多试 3 次）
    if (injects_ >= 3)
        return nullptr;
    ++injects_;
    std::string why;
    if (Inject(pid, why))
        events.emplace_back("游戏线程钩子：DLL 装进游戏了，等它挂好");
    else
        events.emplace_back("游戏线程钩子：没装进去（" + why + "）" + (injects_ >= 3 ? "，不再试了，魔法子弹 / 静默瞄准不生效" : ""));
    lastTry_ = now - 1500; // 装完半秒后就来看
    return nullptr;
}

} // namespace hooklink
