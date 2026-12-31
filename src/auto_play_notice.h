// auto_play_notice.h —— 自动弹奏风险告知（程序内唯一文案源）与授权留痕结构
//
// 文案与 docs/风险告知.md 同步维护：改任何一句，必须同步提升 kAppVersion /
// kRiskDocHash，触发已授权用户重新确认。程序不读外部 md 文件——文案编译进 exe。
// 纯数据结构，不依赖 Win32。
#pragma once

#include <string>
#include <vector>

namespace studio {

// 程序版本 / 文案哈希：确认时的这两个值必须与当前值一致，授权才有效
extern const std::wstring kAppVersion;
// 由 risk_notice_lines() 全文计算（FNV-1a 64，格式 risk-<16 位十六进制>）：
// 只要任意一段文案或 kind 变化，哈希就变化，无需再手工同步常量。
extern const std::wstring kRiskDocHash;
std::wstring risk_doc_hash();

// 告知正文的一段。kind：0 正文 / 1 大标题 / 2 小标题 / 3 项目符号 / 4 结尾提示
struct NoticeLine {
    int kind = 0;
    std::wstring text;
};
const std::vector<NoticeLine>& risk_notice_lines();

// 授权留痕（写 settings.ini [autoplay]）
struct AutoPlayConsent {
    bool         granted = false;
    std::wstring date;      // YYYY-MM-DD，确认当天
    std::wstring version;   // 确认时的程序版本
    std::wstring doc_hash;  // 确认时的告知文案哈希
};

// 四项全中才有效：已授权 + 版本一致 + 文案哈希一致 + 有确认日期。
// 这样即使手改 ini 把 auto_play=true，没有有效留痕也不会注入（闸二）。
bool consent_valid(const AutoPlayConsent& c);

} // namespace studio
