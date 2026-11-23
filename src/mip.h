// 轻影 PhotoLite —— 后台降采样图构建
#pragma once

#include "common.h"

#include <string>
#include <vector>

// 大图缩放跨过 2 的幂次级别时，需要一张降采样副本。实测“解码 + 缩放 + 上传”约 70–80ms，
// 放在 UI 线程上就是一次可感知的卡顿。这里把解码与缩放都放到工作线程，
// UI 线程只做一次小尺寸位图上传（约 1–2ms），所以任何时刻界面都不阻塞。
class MipBuilder {
public:
    // 工作线程完成后 PostMessage 给窗口：wParam = 级别，lParam = 1 成功 / 0 失败
    static constexpr UINT kReadyMessage = WM_APP + 17;

    ~MipBuilder();

    void Init(HWND hwnd);
    void Shutdown();

    // 丢弃尚未完成的请求与结果（换图时调用）
    void Cancel();

    // 请求生成 level 级降采样图（宽度 = 原图 >> level）
    void Request(const std::wstring& path, int level, UINT width, UINT height);

    // UI 线程收到 kReadyMessage 后调用；返回 false 表示这次没有可用结果
    bool Take(int& level, std::vector<BYTE>& pixels, UINT& width, UINT& height);

private:
    struct Job {
        std::wstring path;
        int level = -1;
        UINT width = 0;
        UINT height = 0;
        bool pending = false;
    };

    struct Result {
        int level = -1;
        UINT width = 0;
        UINT height = 0;
        std::vector<BYTE> pixels;
        bool valid = false;
    };

    static DWORD WINAPI ThreadMain(LPVOID param);
    void WorkerLoop();
    void Deliver(int level, bool ok);

    HWND hwnd_ = nullptr;
    HANDLE thread_ = nullptr;
    HANDLE wake_ = nullptr;
    CRITICAL_SECTION lock_{};
    bool lockReady_ = false;
    bool quit_ = false;
    unsigned generation_ = 0;

    Job job_{};
    Result result_{};
};
