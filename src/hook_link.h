#pragma once
// 浮窗这边管注入的 DLL：需要时把 tlou2_hook.dll 装进游戏、连上共享内存、退出时让它自己卸掉。
#include <windows.h>

#include <string>
#include <vector>

#include "hook/magic_ipc.h"

namespace hooklink {

class Link {
public:
    // 确保 DLL 在 pid 这个游戏进程里、钩子挂好了。没好返回 nullptr（每 2 秒最多试一次，不会一直卡住）。
    // 发生了什么写进 events（运行记录用）
    magicipc::Shared* Ensure(DWORD pid, std::vector<std::string>& events);
    magicipc::Shared* Get() const { return sh_ && sh_->dllState == 1 ? sh_ : nullptr; }
    // 游戏退了：丢掉共享内存，下次重新来
    void Reset();
    // 浮窗退出：让 DLL 把钩子摘掉、自己卸载
    void Unload();

private:
    bool Inject(DWORD pid, std::string& why);
    void Close();

    DWORD pid_ = 0;
    HANDLE map_ = nullptr;
    magicipc::Shared* sh_ = nullptr;
    ULONGLONG lastTry_ = 0, firstSeenEvent_ = 0;
    int injects_ = 0;
    bool reportedReady_ = false;
};

} // namespace hooklink
