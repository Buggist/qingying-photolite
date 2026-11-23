#include "mip.h"

#include "image.h"

#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

// 2x2 均值减半（输入输出都是预乘 BGRA）。奇数尺寸时边缘按 clamp 处理。
// 逐级减半比"每次从 6000×4000 重新 Fant 缩放"快一个数量级，而且质量稳定。
void HalveImage(const BYTE* src, UINT sw, UINT sh, size_t sstride, BYTE* dst, UINT dw, UINT dh) {
    for (UINT y = 0; y < dh; ++y) {
        const UINT y0 = std::min(sh - 1u, y * 2u);
        const UINT y1 = std::min(sh - 1u, y * 2u + 1u);
        const BYTE* r0 = src + static_cast<size_t>(y0) * sstride;
        const BYTE* r1 = src + static_cast<size_t>(y1) * sstride;
        BYTE* d = dst + static_cast<size_t>(y) * dw * 4u;
        for (UINT x = 0; x < dw; ++x) {
            const UINT c0 = std::min(sw - 1u, x * 2u) * 4u;
            const UINT c1 = std::min(sw - 1u, x * 2u + 1u) * 4u;
            for (UINT c = 0; c < 4u; ++c) {
                const UINT sum = static_cast<UINT>(r0[c0 + c]) + static_cast<UINT>(r0[c1 + c]) +
                                 static_cast<UINT>(r1[c0 + c]) + static_cast<UINT>(r1[c1 + c]);
                d[x * 4u + c] = static_cast<BYTE>((sum + 2u) >> 2);
            }
        }
    }
}

// 工作线程里独立解码整张图，取回 32bppPBGRA 像素（不碰 UI 线程的 WIC 对象）
bool DecodeFull(const std::wstring& path, std::vector<BYTE>& out, UINT& width, UINT& height) {
    out.clear();
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, wic.PutVoid())) ||
        !wic) {
        return false;
    }

    ImageDoc doc;
    ComPtr<IWICFormatConverter> full;
    std::wstring err;
    if (!LoadImage(wic.Get(), path, doc, full, err)) return false;

    width = doc.width;
    height = doc.height;
    if (width == 0 || height == 0) return false;

    const size_t stride = static_cast<size_t>(width) * 4u;
    out.resize(stride * height);
    return SUCCEEDED(full->CopyPixels(nullptr, static_cast<UINT>(stride),
                                      static_cast<UINT>(out.size()), out.data()));
}

}  // namespace

MipChain::~MipChain() { Shutdown(); }

void MipChain::Init(HWND hwnd) {
    if (thread_) return;
    hwnd_ = hwnd;
    InitializeCriticalSection(&lock_);
    lockReady_ = true;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    quit_ = false;
    thread_ = CreateThread(nullptr, 0, &MipChain::ThreadMain, this, 0, nullptr);
}

void MipChain::Shutdown() {
    if (!lockReady_) return;
    EnterCriticalSection(&lock_);
    quit_ = true;
    job_.pending = false;
    results_.clear();
    LeaveCriticalSection(&lock_);

    if (wake_) SetEvent(wake_);
    if (thread_) {
        WaitForSingleObject(thread_, 5000);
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

void MipChain::Cancel() {
    if (!lockReady_) return;
    EnterCriticalSection(&lock_);
    ++generation_;
    job_.pending = false;
    results_.clear();
    LeaveCriticalSection(&lock_);
}

void MipChain::CancelAndWait(DWORD timeoutMs) {
    Cancel();
    if (!lockReady_) return;

    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        EnterCriticalSection(&lock_);
        const bool busy = busy_;
        LeaveCriticalSection(&lock_);
        if (!busy || GetTickCount64() >= deadline) return;
        Sleep(2);
    }
}

void MipChain::Plan(const std::wstring& path, UINT docW, UINT docH, int maxLevel) {
    if (!lockReady_ || !thread_ || path.empty() || docW == 0 || docH == 0) return;

    maxLevel = std::min(std::max(maxLevel, 1), kMaxPlanLevel);

    // 体积预算：从大级别往小累加（每级是上一级的 1/4，累加很快收敛）
    std::vector<int> levels;
    size_t total = 0;
    for (int k = 1; k <= maxLevel; ++k) {
        const UINT w = std::max<UINT>(1, docW >> k);
        const UINT h = std::max<UINT>(1, docH >> k);
        if (w < 8 || h < 8) break;
        const size_t bytes = static_cast<size_t>(w) * 4u * h;
        if (bytes > kLevelByteBudget) continue;   // 这一级太大，跳过但仍要靠它继续减半
        if (total + bytes > kChainByteBudget) break;
        total += bytes;
        levels.push_back(k);
    }
    if (levels.empty()) return;

    EnterCriticalSection(&lock_);
    ++generation_;          // 旧任务作废
    results_.clear();
    job_.path = path;
    job_.docW = docW;
    job_.docH = docH;
    job_.levels = std::move(levels);
    job_.pending = true;
    LeaveCriticalSection(&lock_);

    SetEvent(wake_);
}

bool MipChain::Push(int level, std::vector<BYTE>&& pixels, UINT width, UINT height) {
    EnterCriticalSection(&lock_);
    if (quit_) {
        LeaveCriticalSection(&lock_);
        return false;
    }
    results_.push_back(Result{level, width, height, std::move(pixels)});
    LeaveCriticalSection(&lock_);

    if (hwnd_) PostMessageW(hwnd_, kLevelReady, static_cast<WPARAM>(level), 1);
    return true;
}

DWORD WINAPI MipChain::ThreadMain(LPVOID param) {
    static_cast<MipChain*>(param)->WorkerLoop();
    return 0;
}

bool MipChain::RunJob(const Job& job, unsigned generation) {
    std::vector<bool> wanted(static_cast<size_t>(kMaxPlanLevel) + 1u, false);
    for (int k : job.levels) {
        if (k >= 1 && k <= kMaxPlanLevel) wanted[static_cast<size_t>(k)] = true;
    }

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninit = SUCCEEDED(comHr);
    const auto done = [needUninit](bool ok) {
        if (needUninit) CoUninitialize();
        return ok;
    };

    std::vector<BYTE> cur;
    UINT curW = 0;
    UINT curH = 0;
    if (!DecodeFull(job.path, cur, curW, curH)) return done(false);

    for (int k = 1; k <= kMaxPlanLevel; ++k) {
        {
            EnterCriticalSection(&lock_);
            const bool stale = (generation != generation_) || quit_;
            LeaveCriticalSection(&lock_);
            if (stale) return done(false);
        }

        const UINT dw = std::max<UINT>(1, curW >> 1);
        const UINT dh = std::max<UINT>(1, curH >> 1);
        if (dw < 4 || dh < 4) break;

        std::vector<BYTE> next(static_cast<size_t>(dw) * 4u * dh);
        HalveImage(cur.data(), curW, curH, static_cast<size_t>(curW) * 4u, next.data(), dw, dh);
        cur.swap(next);
        curW = dw;
        curH = dh;

        if (wanted[static_cast<size_t>(k)]) {
            std::vector<BYTE> copy = cur;   // cur 还要继续减半
            if (!Push(k, std::move(copy), dw, dh)) return done(false);
        }
    }

    return done(true);
}

void MipChain::WorkerLoop() {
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
        busy_ = true;
        LeaveCriticalSection(&lock_);

        RunJob(job, generation);

        EnterCriticalSection(&lock_);
        busy_ = false;
        LeaveCriticalSection(&lock_);
    }
}

bool MipChain::Take(int& level, std::vector<BYTE>& pixels, UINT& width, UINT& height) {
    if (!lockReady_) return false;

    EnterCriticalSection(&lock_);
    const bool ok = !results_.empty();
    if (ok) {
        Result& r = results_.front();
        level = r.level;
        width = r.width;
        height = r.height;
        pixels = std::move(r.pixels);
        results_.erase(results_.begin());
    }
    LeaveCriticalSection(&lock_);
    return ok;
}
