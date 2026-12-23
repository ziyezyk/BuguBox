// auto_play_notice.cpp —— 风险告知文案（编译进 exe）与 consent 校验
#include "auto_play_notice.h"

#include <cstdint>

namespace studio {

namespace {
constexpr uint64_t kFnvOffset = 1469598103934665603ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

uint64_t hash_line(uint64_t h, int kind, const std::wstring& text) {
    h ^= static_cast<uint64_t>(static_cast<uint32_t>(kind));
    h *= kFnvPrime;
    for (wchar_t ch : text) {
        const uint32_t cp = static_cast<uint32_t>(ch);
        h ^= static_cast<uint64_t>(cp & 0xFFu);
        h *= kFnvPrime;
        h ^= static_cast<uint64_t>((cp >> 8) & 0xFFu);
        h *= kFnvPrime;
    }
    h ^= 0x1Fu;   // 行分隔，避免拼接歧义
    h *= kFnvPrime;
    return h;
}
} // namespace

const std::wstring kAppVersion = L"0.8.2";

std::wstring risk_doc_hash() {
    uint64_t h = kFnvOffset;
    for (const NoticeLine& ln : risk_notice_lines()) h = hash_line(h, ln.kind, ln.text);
    static const wchar_t kHex[] = L"0123456789abcdef";
    wchar_t buf[17];
    for (int i = 15; i >= 0; --i) {
        buf[i] = kHex[h & 0xFu];
        h >>= 4;
    }
    buf[16] = L'\0';
    return std::wstring(L"risk-") + buf;
}

const std::wstring kRiskDocHash = risk_doc_hash();

const std::vector<NoticeLine>& risk_notice_lines() {
    // 全文来自 docs/风险告知.md，逐段嵌入；kind 见头文件说明。
    static const std::vector<NoticeLine> lines = {
        {1, L"自动弹奏 · 风险告知"},
        {4, L"在开始前，请完整阅读以下说明。内容较长，请向下滚动至底部。"},

        {2, L"一、这个功能做什么"},
        {0, L"「自动弹奏」会让本程序代替你按下游戏内的琴键，用来试听一首谱子的效果，或用作练习前的示范。"},
        {0, L"开启后，程序会向游戏窗口模拟键盘输入（等价于有一个看不见的手在按 A S D F J K L）。这属于自动化操作。"},
        {0, L"如果你只是想在练习时看到下落提示、自己动手按键，请保持自动弹奏关闭：跟弹悬浮层只读取键盘状态，不产生任何按键事件。"},

        {2, L"二、可能发生什么"},
        {0, L"自动化操作可能被游戏的反作弊系统、运营方后台或用户协议认定为脚本、外挂或第三方辅助工具。一旦被认定，可能面临的后果包括但不限于："},
        {3, L"游戏内警告、限制功能；"},
        {3, L"临时或永久封禁账号；"},
        {3, L"清除游戏数据、撤销已获得的成绩或物品；"},
        {3, L"终止对你提供服务。"},
        {0, L"需要明确的是：本程序不修改游戏文件、不读写游戏内存、不向游戏进程注入任何代码——但这不构成你不受处罚的依据。游戏运营方是否判定违规，依据的是其用户协议与判定规则，而不是本程序做了什么或没做什么。"},
        {0, L"与本程序无关，但与风险有关的一点：自动弹奏的按键时刻由程序计算，间隔几乎完全一致，与人类手指的天然抖动差异极大。这类特征在统计上很容易被区分出来。"},

        {2, L"三、责任"},
        {3, L"是否使用本功能，完全由你自行决定。"},
        {3, L"在适用法律允许的最大范围内，使用本功能所产生的一切后果由你自行承担，开发者不承担任何责任，包括但不限于账号被处罚、数据丢失、以及因使用本功能导致的其他任何直接或间接损失。"},
        {3, L"开发者没有能力、也没有义务就「你的账号会不会被封」给出任何保证。"},

        {2, L"四、你可以怎么做"},
        {3, L"只用跟弹提示（不开启自动弹奏）：不产生任何键盘输入，风险最低。建议绝大多数场景使用这个。"},
        {3, L"开启自动弹奏：需要在本弹窗勾选确认，并承担上述全部风险。"},
        {3, L"随时撤销：设置页可一键撤销授权，撤销后立即关闭代弹并删除确认记录。"},

        {2, L"五、关于你的确认记录"},
        {0, L"勾选确认后，程序会在本机保存一条记录（版本号、确认日期、本文的哈希值），用于判断「你是否在知情状态下同意过」，并支持随时撤销。"},
        {0, L"这条记录只存在你的电脑上，不联网、不上传、不包含任何个人信息。"},

        {4, L"本文件与程序内弹窗同步维护。若你看到的内容与程序内显示不一致，以程序内版本为准，并请把差异反馈到项目 issue。"},
    };
    return lines;
}

bool consent_valid(const AutoPlayConsent& c) {
    return c.granted && !c.date.empty() && c.version == kAppVersion &&
           c.doc_hash == kRiskDocHash;
}

} // namespace studio
