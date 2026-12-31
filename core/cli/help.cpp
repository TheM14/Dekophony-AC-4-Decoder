#include "options.h"

#include <cstdio>

#include "cli/platform.h"

namespace dekophony::cli {

void print_usage(HelpLanguage language) {
    const bool zh = language == HelpLanguage::Chinese ||
                    (language == HelpLanguage::Automatic && prefers_chinese_help());
    const auto section = [zh](const char* chinese, const char* english) {
        std::printf("\n%s\n", zh ? chinese : english);
    };
    const auto option = [zh](const char* syntax, const char* chinese, const char* english) {
        std::printf("  %-31s  %s\n", syntax, zh ? chinese : english);
    };

    std::puts(zh ? "用法  dekophony-ac4 [选项] input" : "Usage: dekophony-ac4 [options] input");
    option("input", "48 kHz AC-4 A-JOC L3/L4 裸流或 MP4", "48 kHz AC-4 A-JOC L3/L4 sync stream or MP4");
    option("-h, --help", "按系统语言显示帮助", "Show help in the system language");
    option("--help=zh, --help=en", "指定中文或英文帮助", "Show help in Chinese or English");
    option("--version", "显示版本并退出", "Print the version and exit");

    section("输出模式（任选一种）", "Output modes (choose one)");
    option("--adm", "ADM BWF 母版（默认）", "ADM BWF master (default)");
    option("--damf", "DAMF 母版", "DAMF master");
    option("--speaker-layout L", "扬声器 WAV，例如 7.1.4", "Speaker WAV, e.g. 7.1.4");
    option("--binaural", "Rosella 双耳 WAV", "Rosella binaural WAV");
    option("--objects", "浮点 WAV，首轨为 LFE 槽，后接对象 1..N", "Float WAV, LFE slot then objects 1..N");
    option("--inspect", "解码并显示统计，不写文件", "Decode and report without writing files");
    option("-o, --output FILE", "默认写入程序旁的 output 目录",
           "Default to output/ next to the executable");

    section("母版和渲染", "Masters and rendering");
    option("--bed-layout L", "ADM 默认 5.1，DAMF 默认 0.1", "Default 5.1 for ADM, 0.1 for DAMF");
    option("--trajectory-mode MODE", "ADM 轨迹 compact（默认）或 dense64",
           "ADM compact (default) or dense64");
    option("--binaural-mode MODE", "对象初值和非 LFE 床声道，后续跟随 OAMD",
           "Initial object and non-LFE bed mode, then follow OAMD");
    option("", "near | mid（默认）| far，母版还可选 off",
           "near | mid (default) | far, also off for masters");
    option("--speaker-output FILE", "扬声器输出路径", "Speaker output path");
    option("--speaker-format F", "float32（默认）或 int24", "float32 (default) or int24");
    option("--speaker-metadata-offset N", "覆盖帧内元数据偏移，单位为采样点",
           "Override frame metadata offset in samples");
    option("--binaural-output FILE", "双耳输出路径", "Binaural output path");
    option("--binaural-format F", "float32（默认）或 int24", "float32 (default) or int24");
    option("--clip-action ACTION", "int24 削波处理，默认 ask", "int24 clipping policy (default ask)");
    option("", "ask | continue | float32 | abort", "ask | continue | float32 | abort");
    option("--personalized-headphone [FILE]", "默认 HRTF/binaural.personalized_headphone",
           "Default HRTF/binaural.personalized_headphone");
    option("--rosella-filterbank N", "滤波器组 1（默认）或 2", "Filterbank 1 (default) or 2");
    option("--binaural-tail-seconds S", "尾音预算（默认 5 秒）", "Tail budget (default 5 seconds)");
    option("--binaural-tail-threshold V", "尾音静音阈值（默认 1e-8）",
           "Tail silence threshold (default 1e-8)");

    section("AC-4 解码", "AC-4 decoding");
    option("--gain-db DB", "对象和 LFE 增益（默认 0 dB）", "Object and LFE gain (default 0 dB)");
    option("--dialnorm", "等同于 --ac4-target-level -31", "Same as --ac4-target-level -31");
    option("--ac4-target-level DBFS", "整数 -31..0，默认 0 旁路",
           "Integer -31..0, default 0 bypasses dialnorm");
    option("--bandwidth MODE", "full（默认 64 子带）| objects | extended",
           "full (default 64 bands) | objects | extended");
    option("--dsp-mode MODE", "analytic（默认）| packed | published",
           "analytic (default) | packed | published");
    option("--core-mode MODE", "adaptive（默认）| full", "adaptive (default) | full");
    option("--lowband-only", "跳过 A-SPX", "Bypass A-SPX");
    option("--signalled-preflat", "按码流应用 A-SPX 预平坦化", "Apply signalled A-SPX pre-flattening");
    option("--skip-first-frame", "将首包作为静音预卷", "Decode the first packet as silent pre-roll");
    option("--keep-delay", "保留 PCM 和元数据的对齐延迟", "Retain alignment delay on PCM and metadata");

    section("处理范围和诊断", "Range and diagnostics");
    option("--duration S", "按秒限制，向上取整到整包", "Limit seconds, rounded up to whole packets");
    option("--limit N", "处理前 N 包", "Process the first N packets");
    option("--dry-run", "探测输入并显示输出路径，不写文件",
           "Probe input and show path without writing files");
    option("--progress-every N", "每 N 包报告一次进度", "Report progress every N packets");
    option("--no-progress", "关闭进度，保留摘要", "Hide progress and retain summary");
    option("--quiet", "关闭进度和摘要", "Suppress progress and summary");
}

}  // namespace dekophony::cli
