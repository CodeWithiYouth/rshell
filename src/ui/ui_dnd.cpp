#include "ui_dnd.h"

#include <atomic>
#include <vector>

#include "dnd_virtual_file.h"
#include "ui_post.h"  // postPayload
#include "util.h"     // toWide / toUtf8

namespace rshell::dndui {

namespace {

Host g_host;

// 把拖放层的事件投递到界面线程（可能在资源管理器的复制线程上调用）。
void postEvent(UINT_PTR connectionId, const dnd::Event& event) {
    const HWND mainWindow = g_host.mainWindow ? g_host.mainWindow() : nullptr;
    if (!mainWindow) return;
    auto* message = new FsEvent();
    switch (event.kind) {
        case dnd::EventKind::Started:
            message->kind = FsEventKind::Started;
            message->message = toUtf8(event.name);  // Started 用文件名
            break;
        case dnd::EventKind::Progress:
            message->kind = FsEventKind::Progress;
            break;
        case dnd::EventKind::Done:
            message->kind = FsEventKind::Done;
            message->message = toUtf8(event.name);
            break;
        case dnd::EventKind::Cancelled:
            message->kind = FsEventKind::Cancelled;
            break;
        case dnd::EventKind::Failed:
            message->kind = FsEventKind::Error;
            message->message = event.message;
            break;
    }
    message->path = event.key;
    message->bytes = event.done;
    message->total = event.total;
    message->cancel = event.cancel;
    ui::postPayload(mainWindow, g_host.fsEventMessage, connectionId, message);
}

// 拖动源：Esc 取消、松手放下；光标用系统默认样式（拖影由目标自己画）
class DropSource : public IDropSource {
public:
    HRESULT QueryInterface(REFIID id, void** out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (id == IID_IUnknown || id == IID_IDropSource) {
            *out = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG AddRef() override { return static_cast<ULONG>(++ref_); }
    ULONG Release() override {
        const LONG left = --ref_;
        if (left == 0) delete this;
        return static_cast<ULONG>(left);
    }
    HRESULT QueryContinueDrag(BOOL escape, DWORD keys) override {
        if (escape) return DRAGDROP_S_CANCEL;
        if (!(keys & (MK_LBUTTON | MK_RBUTTON))) return DRAGDROP_S_DROP;
        return S_OK;
    }
    HRESULT GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }

private:
    ~DropSource() = default;
    LONG ref_ = 1;
};

}  // namespace

void configure(const Host& host) { g_host = host; }

bool beginDragOut(const RemoteEntry& entry, bool fsReady, const std::shared_ptr<RemoteFs>& fs,
                  UINT_PTR connectionId) {
    if (entry.isDir() || !fsReady || !fs) return false;

    std::vector<dnd::VirtualFile> files;
    dnd::VirtualFile file;
    file.key = entry.path;
    file.name = toWide(entry.name);
    file.size = entry.size;
    file.cancel = std::make_shared<std::atomic<bool>>(false);
    files.push_back(std::move(file));

    dnd::ReaderFactory factory = [fs](const std::string& key, std::string* error) {
        dnd::Reader reader;
        auto source = fs->openReader(key, error);
        if (!source) return reader;
        reader.size = [source, fs]() { return source->size(); };
        reader.read = [source, fs](char* buffer, std::size_t capacity, std::string* readError) {
            return source->read(buffer, capacity, readError);
        };
        reader.close = [source, fs]() { source->close(); };
        return reader;
    };

    auto* data = new dnd::VirtualFileData(
        std::move(files), std::move(factory),
        [connectionId](const dnd::Event& event) { postEvent(connectionId, event); });
    // 「下载不卡 UI」的关键：先声明允许目标后台取数，放置目标才会自己起线程读流
    // 并立刻从 Drop 返回；DoDragDrop 一返回，UI 线程马上回到消息循环，后面的
    // 下载全在后台线程（我们的预取线程 + 目标的复制线程）上跑。
    data->SetAsyncMode(TRUE);
    auto* source = new DropSource();
    DWORD effect = DROPEFFECT_NONE;
    const HRESULT hr = DoDragDrop(data, source, DROPEFFECT_COPY, &effect);
    // 必须在 Release 之前问：TRUE 表示目标已经把取数挪到后台线程，
    // 此刻传输还没结束，进度以 FsEvent 为准。
    BOOL inProgress = FALSE;
    data->InOperation(&inProgress);
    source->Release();
    data->Release();

    auto status = [](const std::wstring& text) {
        if (g_host.status) g_host.status(text);
    };
    if (FAILED(hr) || effect == DROPEFFECT_NONE) {
        status(L"没有放到目标位置，" + toWide(entry.name) + L" 未下载");
        return false;
    }
    // 真正落到哪个目录由资源管理器决定；进度从松手那一刻开始在状态栏里走
    if (inProgress == TRUE) {
        status(L"正在后台下载 " + toWide(entry.name) + L"，窗口可以继续操作…");
    } else {
        status(L"正在把 " + toWide(entry.name) + L" 下载到拖放位置…");
    }
    return true;
}

}  // namespace rshell::dndui
