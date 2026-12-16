// ai_tools_probe.cpp - AI 工具链对真实 SSH/SFTP 的端到端冒烟测试
//
// 用法:
//   python tests/sftp_test_server.py --root build_tmp/airoot --port 2299 ^
//       --user tester --password testpass
//   build\modern\rshell_ai_probe.exe 127.0.0.1 2299 tester testpass
//
// 覆盖：命令执行与退出码、写文件、读回、列目录、读路径黑名单、输出脱敏。
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>

#include "ai_ssh_backend.h"
#include "ai_session.h"
#include "ai_tools.h"
#include "remote_fs.h"
#include "ssh_session.h"
#include "util.h"

using namespace rshell;

int main(int argc, char** argv) {
    if (argc < 5) {
        std::cerr << "用法: ai_tools_probe <host> <port> <user> <password>\n";
        return 2;
    }

    ConnectionOptions options;
    options.host = argv[1];
    options.port = std::atoi(argv[2]);
    options.user = argv[3];
    options.password = argv[4];
    options.timeoutSec = 10;
    options.verifyHostKey = false;  // 只用于本地测试服务器

    Libssh2Runtime runtime;
    RemoteFs fs;
    fs.setSampleInterval(0);  // 不要后台采样，避免和命令计时互相干扰
    fs.setCallbacks(RemoteFsCallbacks{
        [](const FsEvent& event) {
            if (event.kind == FsEventKind::Failed)
                std::cerr << "文件连接失败：" << event.message << "\n";
        },
        [](const RemoteStats&) {}});

    int failures = 0;
    auto expect = [&failures](bool ok, const char* what) {
        std::cout << (ok ? "  ok   " : "  FAIL ") << what << std::endl;
        if (!ok) ++failures;
    };

    fs.start(options);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while ((!fs.ready() || !fs.sftpReady()) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

    if (!fs.ready()) {
        std::cerr << "连接未就绪，放弃\n";
        fs.stop();
        return 1;
    }
    expect(fs.sftpReady(), "SFTP 子系统就绪");

    ai::SshToolBackend backend(fs);
    ai::ToolRegistry registry(backend);

    // 1) 命令执行
    const ai::ToolResult echo = registry.execute("run_command", R"({"command":"echo hello-ai"})");
    expect(echo.ok, "echo 命令退出码为 0");
    expect(echo.json.find("hello-ai") != std::string::npos, "命令输出回传");

    // 2) 非零退出码要能带回来
    const ai::ToolResult failed = registry.execute("run_command", R"({"command":"exit 3"})");
    expect(!failed.ok, "非零退出码判定为失败");
    expect(failed.json.find("\"exit_code\":3") != std::string::npos, "退出码原样回传");

    // 3) 输出脱敏
    const ai::ToolResult secret =
        registry.execute("run_command", R"({"command":"echo AKIAABCDEFGHIJKLMNOP"})");
    expect(secret.json.find("AKIAABCDEFGHIJKLMNOP") == std::string::npos, "输出中的凭据被隐藏");
    expect(secret.json.find("redacted") != std::string::npos, "脱敏标记存在");

    // 4) 写文件
    const ai::ToolResult wrote = registry.execute(
        "write_file", R"({"path":"/ai_probe.txt","content":"alpha\nbeta\n"})");
    expect(wrote.ok, "写入远端文件");

    // 5) 读回
    const ai::ToolResult read = registry.execute("read_file", R"({"path":"/ai_probe.txt"})");
    expect(read.ok, "读回远端文件");
    expect(read.json.find("beta") != std::string::npos, "读回的内容正确");

    // 6) 列目录
    const ai::ToolResult listed = registry.execute("list_dir", R"({"path":"/"})");
    expect(listed.ok, "列目录成功");
    expect(listed.json.find("ai_probe.txt") != std::string::npos, "目录里能看到刚写的文件");

    // 7) 读取被策略拒绝，且不访问远端
    const ai::ToolResult denied = registry.execute("read_file", R"({"path":"~/.ssh/id_rsa"})");
    expect(!denied.ok && denied.denied, "私钥路径被安全策略拒绝");

    // 8) 不存在的文件给出明确错误
    const ai::ToolResult missing =
        registry.execute("read_file", R"({"path":"/ai_probe_missing.txt"})");
    expect(!missing.ok && !missing.denied, "不存在的文件报错而不是静默成功");

    // The real SFTP backend must distinguish exact EOF from one byte too many.
    const std::string historyDir = "/ai-history-boundary";
    std::string historyError;
    expect(backend.makeDir(historyDir, historyError), "create temporary history directory");
    ai::SessionRecord history;
    history.title = "history boundary";
    history.created = history.updated = 1700014400;
    history.messages.push_back({true, "中文🙂\"\\\n"});
    const std::size_t overhead = ai::serializeSession(history).size();
    history.messages.back().text.append(ai::kMaxSessionFileBytes - overhead, 'x');
    const std::string exactJson = ai::serializeSession(history);
    const std::string historyFile = ai::sessionFileName(history, history.created);
    expect(exactJson.size() == ai::kMaxSessionFileBytes, "history fixture is exactly 512 KiB");
    expect(ai::writeSessionFile(backend, historyDir, historyFile, history, historyError),
           "save exact-limit history over SFTP");
    ai::StoredSession restored;
    expect(ai::readSessionFile(backend, historyDir, historyFile, restored, historyError) &&
               ai::serializeSession(restored.record) == exactJson,
           "reopen exact-limit history without false truncation");
    history.messages.back().text.push_back('x');
    expect(!ai::writeSessionFile(backend, historyDir, historyFile, history, historyError),
           "reject history one byte over the budget");
    expect(ai::readSessionFile(backend, historyDir, historyFile, restored, historyError) &&
               ai::serializeSession(restored.record) == exactJson,
           "rejected history keeps the original remote record readable");
    const std::string oversized = ai::serializeSession(history);
    expect(backend.writeFile(historyDir + "/" + historyFile, oversized, historyError, ""),
           "create oversized legacy fixture over SFTP");
    std::string bounded;
    bool truncated = false;
    expect(backend.readFile(historyDir + "/" + historyFile, ai::kMaxSessionFileBytes,
                            bounded, truncated, historyError, "") &&
               bounded.size() == ai::kMaxSessionFileBytes && truncated,
           "real SFTP identifies one extra byte as truncation");
    expect(!ai::readSessionFile(backend, historyDir, historyFile, restored, historyError) &&
               ai::serializeSession(restored.record) == exactJson,
           "oversized remote history does not replace the open conversation");

    // 9) SFTP 文件传输：上传本机文件，再下载回来比对内容
    {
        namespace fsys = std::filesystem;
        const auto tempDir = fsys::temp_directory_path() / "rshell-transfer-probe";
        fsys::create_directories(tempDir);
        const auto localSource = tempDir / "source.bin";
        const auto localTarget = tempDir / "downloaded.bin";
        std::string payload;
        for (int i = 0; i < 500; ++i) payload += "transfer-payload-" + std::to_string(i) + "\n";
        {
            std::ofstream out(localSource, std::ios::binary);
            out << payload;
        }
        fsys::remove(localTarget);

        const std::string remotePath = "/ai-transfer-probe.bin";
        ai::Json uploadArgs = ai::Json::object();
        uploadArgs["direction"] = ai::Json::string("upload");
        uploadArgs["local_path"] = ai::Json::string(pathToUtf8(localSource));
        uploadArgs["remote_path"] = ai::Json::string(remotePath);
        const ai::ToolResult up = registry.execute("transfer_file", uploadArgs.dump());
        expect(up.ok, "upload local file over SFTP");

        ai::Json downloadArgs = ai::Json::object();
        downloadArgs["direction"] = ai::Json::string("download");
        downloadArgs["remote_path"] = ai::Json::string(remotePath);
        downloadArgs["local_path"] = ai::Json::string(pathToUtf8(localTarget));
        const ai::ToolResult down = registry.execute("transfer_file", downloadArgs.dump());
        expect(down.ok, "download remote file over SFTP");

        std::ifstream in(localTarget, std::ios::binary);
        const std::string downloaded((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
        expect(downloaded == payload, "downloaded content matches the uploaded file");

        ai::Json cleanArgs = ai::Json::object();
        cleanArgs["command"] = ai::Json::string("rm -f " + remotePath);
        cleanArgs["intent"] = ai::Json::string("清理传输测试文件");
        registry.execute("run_command", cleanArgs.dump());
    }

    fs.stop();
    std::cout << (failures == 0 ? "PASS" : "FAIL") << "\n";
    return failures == 0 ? 0 : 1;
}
