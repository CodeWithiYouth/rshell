// progress.cpp
#include "progress.h"

#include <cstdio>
#include <string>

#include "util.h"

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace rshell {

namespace {

bool stderrIsTty() {
#ifdef _WIN32
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(STDERR_FILENO) != 0;
#endif
}

// 进度条只是往 stderr 写一段文本。走 std::cerr 的话，凡是链上 progress.obj 的
// 程序（GUI 也链它）都得连带链上 iostream。
void emit(const std::string& text) {
    std::fwrite(text.data(), 1, text.size(), stderr);
    std::fflush(stderr);
}

std::string clearLine() { return std::string("\r") + std::string(96, ' ') + "\r"; }

}  // namespace

ProgressBar::ProgressBar(std::string label, std::uint64_t total, bool enabled)
    : label_(std::move(label)), total_(total) {
    enabled_ = enabled && stderrIsTty();
    startTime_ = monotonicSeconds();
    lastRender_ = startTime_;
}

ProgressBar::~ProgressBar() {
    if (enabled_ && drawn_ && !finished_) emit(clearLine());
}

std::string ProgressBar::line(std::uint64_t done) const {
    return label_ + "  " + formatProgress(done, total_, rate_);
}

void ProgressBar::render(std::uint64_t done, bool newline) {
    // 原来分三次写 cerr；拼成一个串一次写完，少两次流操作
    std::string painted = "\r" + line(done);
    if (painted.size() < 96) painted.append(96 - painted.size(), ' ');
    if (newline) painted += '\n';
    emit(painted);
    drawn_ = true;
}

void ProgressBar::update(std::uint64_t done) {
    if (finished_) return;
    double now = monotonicSeconds();
    elapsed_ = now - startTime_;
    if (elapsed_ > 0.0) rate_ = static_cast<double>(done) / elapsed_;
    if (!enabled_) return;
    if (now - lastRender_ < 0.1 && done < total_) return;
    lastRender_ = now;
    render(done, false);
}

void ProgressBar::finish(std::uint64_t done, bool success) {
    if (finished_) return;
    finished_ = true;
    double now = monotonicSeconds();
    elapsed_ = now - startTime_;
    if (elapsed_ > 0.0) rate_ = static_cast<double>(done) / elapsed_;
    if (!enabled_) return;
    if (success) {
        render(done, true);
    } else {
        emit(clearLine());
        drawn_ = false;
    }
}

}  // namespace rshell
