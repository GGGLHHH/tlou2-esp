#pragma once
// 从游戏自己的安装目录读本地化文字（不往程序里打包任何游戏文字）。
// 文字表在 build\pc\main\core.psarc 里的 text2/<语言>.common：外层是 DSAR（分块 LZ4），里面是 PSARC（分块 zlib），
// 表本身 = {u32 个数, 每条 {u64 文字键, u64 偏移}, 然后是以 0 结尾的 UTF-8 字符串}。格式见 docs/findings.md 第 20 节
#include <windows.h>

#include <cstdint>
#include <string>
#include <unordered_map>

namespace textdb {

// lang：chs 简体、chi 繁体、eng 英文……成功返回 true；失败原因写进 err
bool LoadCommon(const std::wstring& coreArchive, const char* lang, std::unordered_map<uint64_t, std::string>& out, std::string& err);

} // namespace textdb
