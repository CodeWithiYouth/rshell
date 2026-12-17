// mem_probe.cpp - 运行内存分布探针：按子系统逐项量 PrivateUsage / WorkingSet 增量
//
// 每一项都是「建起来 -> 量峰值 -> 析构 -> 量回落」，所以 peak 列是该子系统的
// 真实占用，after 列能看出释放后堆有没有还回去。离线部分不需要服务器；
// 带 --port 时额外量一条真实 SSH 连接 + shell 通道。
//
// 用法：
//   rshell_mem_probe.exe
//   rshell_mem_probe.exe --port 2222
// 配套驱动：python tests/mem_e2e.py --exe <此目标路径>

#include <windows.h>
#include <psapi.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "md_render.h"
#include "remote_fs.h"
#include "shell_output_buffer.h"
#include "ssh_shell.h"
#include "terminal.h"
#include "ui_fonts.h"
#include "ui_gdi.h"
#include "util.h"

using namespace rshell;  // Terminal / RemoteEntry / md:: / ui:: 都在这个命名空间下

namespace {

struct Snapshot {
    std::size_t working = 0;
    std::size_t privateBytes = 0;
};

Snapshot snap() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    // PROCESS_MEMORY_COUNTERS_EX 的前半就是 PROCESS_MEMORY_COUNTERS
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
                              reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                              sizeof(counters))) return {};
    return {counters.WorkingSetSize, counters.PrivateUsage};
}

long long diff(std::size_t from, std::size_t to) {
    return static_cast<long long>(to) - static_cast<long long>(from);
}

// --only N 时只跑第 N 节，让每一节都从同一个干净基线起量：
// CRT 堆会复用前面几节释放掉的块，连着跑会让后一节少算。
int g_only = 0;
int g_index = 0;

// body 内部自己控制构造与析构顺序：构造完调 peak = snap()，离开 body 时析构。
template <class Body>
void measure(const char* label, Body body) {
    ++g_index;
    if (g_only != 0 && g_only != g_index) return;
    const Snapshot before = snap();
    Snapshot peak = before;
    body(peak);
    const Snapshot after = snap();
    std::printf("%-46s | %+11lld | %+11lld | %+11lld\n", label,
                diff(before.privateBytes, peak.privateBytes),
                diff(before.privateBytes, after.privateBytes),
                diff(before.working, peak.working));
}

void printHeader() {
    std::printf("%-46s | %11s | %11s | %11s\n", "项目", "峰值private", "释放后private", "峰值working");
    std::printf("%-46s | %11s | %11s | %11s\n",
                std::string(46, '-').c_str(), std::string(11, '-').c_str(),
                std::string(11, '-').c_str(), std::string(11, '-').c_str());
}

// 一段贴近真实回答的 Markdown：标题、正文、代码块、列表混排。
std::wstring makeMarkdown(std::size_t targetBytes) {
    std::wstring out;
    int section = 0;
    while (out.size() * 2 < targetBytes) {
        out += L"## 第 " + std::to_wstring(++section) + L" 节：部署与回滚\r\n\r\n";
        out += L"这一段说明为什么要在预发环境先跑一遍：终端会话、SFTP 通道与 AI 流式各自占内存，"
               L"混在一起时峰值不好归因，所以逐项拆开量。代码块如下：\r\n\r\n";
        out += L"```powershell\r\n";
        out += L"ssh -p 2222 tester@127.0.0.1\r\n";
        out += L"sftp> get /home/tester/documents/report.pdf\r\n";
        out += L"```\r\n\r\n";
        out += L"- 列表项一：回滚缓冲按行裁剪\r\n";
        out += L"- 列表项二：输出队列有背压上限\r\n";
        out += L"- 列表项三：目录缓存全量常驻\r\n\r\n";
    }
    return out;
}

// 终端喂满回滚：每行一段中文混排文本，超过 maxScrollback 后由 Terminal 自己裁剪。
void fillScrollback(Terminal& term, int lines) {
    std::string line;
    for (int i = 0; i < lines; ++i) {
        line = "rshell probe line " + std::to_string(i) +
               " - 中文混排与 ASCII 填充文本，用来把回滚缓冲压到上限";
        term.feed(line);
        term.feed("\r\n");
    }
}

struct FontRig {
    HDC screen = nullptr;
    HDC dc = nullptr;
    md::Style style;
    std::vector<HFONT> owned;

    FontRig() {
        screen = GetDC(nullptr);
        dc = CreateCompatibleDC(screen);
        style.normal = ui::makeFont(16, FW_NORMAL, L"Segoe UI");
        style.bold = ui::makeFont(16, FW_BOLD, L"Segoe UI");
        style.mono = ui::makeFont(16, FW_NORMAL, L"Consolas", true);
        owned = {style.normal, style.bold, style.mono};  // italic 留空，md_render 回退到 normal
    }
    ~FontRig() {
        for (HFONT font : owned) if (font) DeleteObject(font);
        if (dc) DeleteDC(dc);
        if (screen) ReleaseDC(nullptr, screen);
    }
};

}  // namespace

int main(int argc, char** argv) {
    int port = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) port = std::atoi(argv[++i]);
        else if (arg == "--only" && i + 1 < argc) g_only = std::atoi(argv[++i]);
    }

    // 被脚本用管道收走时 stdout 是全缓冲的，崩了就什么都看不到
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    std::printf("rshell 运行内存分布探针\n");
    const Snapshot baseline = snap();
    std::printf("进程基线：private %zu B (%.2f MB) / working %zu B (%.2f MB)\n\n",
                baseline.privateBytes, baseline.privateBytes / 1048576.0,
                baseline.working, baseline.working / 1048576.0);
    printHeader();

    // ---- 终端 ----
    measure("终端 120x40 空网格", [](Snapshot& peak) {
        Terminal term(120, 40);
        peak = snap();
    });

    measure("终端满回滚 5000 行 x 120 列", [](Snapshot& peak) {
        Terminal term(120, 40);
        fillScrollback(term, 5200);
        peak = snap();
    });

    measure("终端满回滚 + 备用屏快照", [](Snapshot& peak) {
        Terminal term(120, 40);
        fillScrollback(term, 5200);
        term.feed("\x1b[?1049h");
        peak = snap();
    });

    measure("终端 80x24 满回滚（默认尺寸）", [](Snapshot& peak) {
        Terminal term(80, 24);
        fillScrollback(term, 5200);
        peak = snap();
    });

    // ---- 输出背压队列 ----
    measure("输出队列填满 8 MiB（64 KB x 128 块）", [](Snapshot& peak) {
        ShellOutputBuffer buffer;  // 默认 8 MiB 上限
        std::string chunk(64 * 1024, 'x');
        for (int i = 0; i < 128; ++i) {
            if (!buffer.push(chunk, [] { return true; })) break;
        }
        peak = snap();
    });

    // ---- 目录缓存 ----
    measure("目录缓存 1000 条 RemoteEntry", [](Snapshot& peak) {
        std::vector<RemoteEntry> entries;
        entries.reserve(1000);
        for (int i = 0; i < 1000; ++i) {
            RemoteEntry entry;
            entry.name = "report-2026-" + std::to_string(i) + ".pdf";
            entry.path = "/home/tester/documents/projects/rshell/" + entry.name;
            entry.size = 123456;
            entry.mode = 0100644;
            entry.mtime = 1700000000;
            entries.push_back(std::move(entry));
        }
        peak = snap();
    });

    measure("目录缓存 5000 条 RemoteEntry", [](Snapshot& peak) {
        std::vector<RemoteEntry> entries;
        entries.reserve(5000);
        for (int i = 0; i < 5000; ++i) {
            RemoteEntry entry;
            entry.name = "report-2026-" + std::to_string(i) + ".pdf";
            entry.path = "/home/tester/documents/projects/rshell/" + entry.name;
            entry.size = 123456;
            entry.mode = 0100644;
            entry.mtime = 1700000000;
            entries.push_back(std::move(entry));
        }
        peak = snap();
    });

    // ---- AI 文本与排版 ----
    measure("AI 文本累积 64 KB（仅 wstring）", [](Snapshot& peak) {
        std::vector<std::wstring> items;
        const std::wstring source = makeMarkdown(64 * 1024);
        for (int i = 0; i < 8; ++i) items.push_back(source);
        peak = snap();
    });

    measure("AI 排版缓存 16 KB Markdown", [](Snapshot& peak) {
        FontRig rig;
        md::LayoutCache cache;
        cache.build(rig.dc, 900, makeMarkdown(16 * 1024), rig.style);
        peak = snap();
    });

    measure("AI 排版缓存 64 KB Markdown", [](Snapshot& peak) {
        FontRig rig;
        md::LayoutCache cache;
        cache.build(rig.dc, 900, makeMarkdown(64 * 1024), rig.style);
        peak = snap();
    });

    measure("AI 排版缓存 256 KB Markdown", [](Snapshot& peak) {
        FontRig rig;
        md::LayoutCache cache;
        cache.build(rig.dc, 900, makeMarkdown(256 * 1024), rig.style);
        peak = snap();
    });

    // ---- 双缓冲位图 ----
    // CreateCompatibleBitmap 的像素数据走 GDI 堆，不进 PrivateUsage，
    // 所以这里把尺寸写进标签，只用 working 列和 ensure 结果佐证。
    auto measureBackBuffer = [](const char* label, int width, int height) {
        const std::string titled =
            std::string(label) + "（位图 " + std::to_string(width * height * 4) + " B，GDI 堆）";
        measure(titled.c_str(), [width, height](Snapshot& peak) {
            HDC screen = GetDC(nullptr);
            ui::BackBuffer buffer;
            const bool ok = buffer.ensure(screen, width, height);
            if (!ok) std::printf("    ensure 失败\n");
            peak = snap();
            ReleaseDC(nullptr, screen);
        });
    };
    measureBackBuffer("主窗口双缓冲 1120x720", 1120, 720);
    measureBackBuffer("主窗口双缓冲 1920x1080", 1920, 1080);

    // ---- 每标签聚合 ----
    measure("单个标签聚合（终端+队列+目录）", [](Snapshot& peak) {
        Terminal term(120, 40);
        fillScrollback(term, 5200);
        ShellOutputBuffer buffer;
        std::string chunk(64 * 1024, 'x');
        for (int i = 0; i < 128; ++i) {
            if (!buffer.push(chunk, [] { return true; })) break;
        }
        std::vector<RemoteEntry> entries;
        entries.reserve(5000);
        for (int i = 0; i < 5000; ++i) {
            RemoteEntry entry;
            entry.name = "report-2026-" + std::to_string(i) + ".pdf";
            entry.path = "/home/tester/documents/projects/rshell/" + entry.name;
            entries.push_back(std::move(entry));
        }
        peak = snap();
    });

    // ---- GUI 侧进程级开销 ----
    // 真实 rshell-gui 空闲就占约 37 MB private，远大于本探针的基线，
    // 这两节用来查 GDI+ 与字体回退链占了多少。
    measure("GDI+ 进程级初始化", [](Snapshot& peak) {
        ui::initGdiplus();
        peak = snap();
        ui::shutdownGdiplus();
    });

    measure("整套字体 + 字形回退链（16 px）", [](Snapshot& peak) {
        ui::FontMetrics metrics;
        ui::createFontSet(nullptr, 16, metrics);  // 句柄由 ui_fonts 持有，releaseFonts 收
        peak = snap();
        ui::releaseFonts();
    });

    // ---- 真实连接 ----
    if (port > 0) {
        // Winsock 与 libssh2 的进程级初始化，和 CLI / GUI 入口一样先建起来
        Libssh2Runtime runtime;
        measure("真实 SSH 连接 + shell 通道", [port](Snapshot& peak) {
            ConnectionOptions options;
            options.host = "127.0.0.1";
            options.port = port;
            options.user = "tester";
            options.password = "testpass";
            options.allowDefaultKeys = false;
            options.verifyHostKey = false;
            options.timeoutSec = 20;
            SshShell shell;
            shell.setCallbacks(ShellCallbacks{});
            try {
                shell.start(options, "xterm-256color", 120, 40);
            } catch (const std::exception& error) {
                std::printf("    连接失败：%s\n", error.what());
                return;
            }
            peak = snap();
            shell.close();
        });
    }

    std::printf("\n完成\n");
    return 0;
}