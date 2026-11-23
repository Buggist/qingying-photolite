#include "mip.h"

#include "image.h"

#include <wincodec.h>

namespace {

// 工作线程里完成“解码 + 缩放 + 取像素”，全程不碰 UI 线程
bool BuildScaledPixels(const std::wstring& path, UINT width, UINT height, std::vector<BYTE>& out) {
    out.clear();
    if (path.empty() || width == 0 || height == 0) return false;

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninit = SUCCEEDED(comHr);

    bool ok = false;
    {
        ComPtr<IWICImagingFactory> wic;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_IWICImagingFactory, wic.PutVoid())) &&
            wic) {
            ImageDoc doc;
            ComPtr<IWICFormatConverter> full;
            std::wstring err;
            if (LoadImage(wic.Get(), path, doc, full, err)) {
                ComPtr<IWICFormatConverter> scaled;
                if (ScaleImage(wic.Get(), full.Get(), width, height, scaled)) {
                    const UINT stride = width * 4;
                    out.resize(static_cast<size_t>(stride) * height);
                    ok = SUCCEEDED(scaled->CopyPixels(nullptr, stride,
                                                      static_cast<UINT>(out.size()), out.data()));
                }
            }
        }
    }

    if (needUninit) CoUninitialize();
    if (!ok) out.clear();
    return ok;
}

}  // namespace

MipBuilder::~MipBuilder() { Shutdown(); }

void MipBuilder::Init(HWND hwnd) {
    if (thread_) return;
    hwnd_ = hwnd;
    InitializeCriticalSection(&lock_);
    lockReady_ = true;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    quit_ = false;
    thread_ = CreateThread(nullptr, 0, &MipBuilder::ThreadMain, this, 0, nullptr);
}

void MipBuilder::Shutdown() {
    if (!lockReady_) return;
    EnterCriticalSection(&lock_);
    quit_ = true;
    job_.pending = false;
    LeaveCriticalSection(&lock_);

    if (wake_) SetEvent(wake_);
    if (thread_) {
        WaitForSingleObject(thread_, 3000);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (wake_) {
        CloseHandle(wake_);
        wake_ = nullptr;
    }
    DeleteCriticalSection(&lock_);
    lockReady_ = false;
}

void MipBuilder::Cancel() {
    if (!lockReady_) return;
    EnterCriticalSection(&lock_);
    ++generation_;
    job_.pending = false;
    result_.valid = false;
    result_.pixels.clear();
    LeaveCriticalSection(&lock_);
}

void MipBuilder::Request(const std::wstring& path, int level, UINT width, UINT height) {
    if (!lockReady_ || !thread_) return;

    EnterCriticalSection(&lock_);
    job_.path = path;
    job_.level = level;
    job_.width = width;
    job_.height = height;
    job_.pending = true;
    LeaveCriticalSection(&lock_);

    SetEvent(wake_);
}

void MipBuilder::Deliver(int level, bool ok) {
    if (hwnd_) PostMessageW(hwnd_, kReadyMessage, static_cast<WPARAM>(level), ok ? 1 : 0);
}

DWORD WINAPI MipBuilder::ThreadMain(LPVOID param) {
    static_cast<MipBuilder*>(param)->WorkerLoop();
    return 0;
}

void MipBuilder::WorkerLoop() {
    for (;;) {
        Job job;
        unsigned generation = 0;

        EnterCriticalSection(&lock_);
        if (quit_) {
            LeaveCriticalSection(&lock_);
            return;
        }
        if (!job_.pending) {
            LeaveCriticalSection(&lock_);
            WaitForSingleObject(wake_, INFINITE);
            continue;
        }
        job = job_;
        job_.pending = false;
        generation = generation_;
        LeaveCriticalSection(&lock_);

        std::vector<BYTE> pixels;
        const bool ok = BuildScaledPixels(job.path, job.width, job.height, pixels);

        EnterCriticalSection(&lock_);
        const bool stale = (generation != generation_) || quit_;
        if (!stale && ok) {
            result_.level = job.level;
            result_.width = job.width;
            result_.height = job.height;
            result_.pixels = std::move(pixels);
            result_.valid = true;
        }
        LeaveCriticalSection(&lock_);

        if (!stale) Deliver(job.level, ok);
    }
}

bool MipBuilder::Take(int& level, std::vector<BYTE>& pixels, UINT& width, UINT& height) {
    if (!lockReady_) return false;

    EnterCriticalSection(&lock_);
    const bool ok = result_.valid;
    if (ok) {
        level = result_.level;
        width = result_.width;
        height = result_.height;
        pixels = std::move(result_.pixels);
        result_.valid = false;
    }
    LeaveCriticalSection(&lock_);
    return ok;
}
