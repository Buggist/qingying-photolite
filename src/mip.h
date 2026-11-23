// 轻影 PhotoLite —— 后台降采样金字塔
#pragma once

#include "common.h"

#include <string>
#include <vector>

// 缩放体验的关键：任何一个显示比例下，都要有一张"分辨率刚好够用"的位图可以立刻画。
// 只做一张、而且等缩放停手再补，用户就会看到"先模糊一下、再变清晰"。
//
// 这里的做法：图片加载后，工作线程一次解码，逐级减半（2x2 均值）生成 1/2^k 全套级别，
// 每做好一级就 PostMessage 回 UI 线程。UI 线程只做小位图上传，缩放时直接按比例挑一级，
// 从不等待、也从不放大一张不够分辨率的图。
class MipChain {
public:
    // 工作线程每完成一级就 PostMessage：wParam = level，lParam = 1 成功 / 0 失败
    static constexpr UINT kLevelReady = WM_APP + 17;

    // 级别上限：1/256 对任何图片都远小于窗口，再多没意义
    static constexpr int kMaxPlanLevel = 8;

    // 单级体积上限（字节）：超过就跳过该级，避免一张 24MP 图多出几十 MB
    static constexpr size_t kLevelByteBudget = 28u * 1024u * 1024u;
    // 金字塔总体积上限（字节），从大到小累加，超出就停
    static constexpr size_t kChainByteBudget = 40u * 1024u * 1024u;

    ~MipChain();

    void Init(HWND hwnd);
    void Shutdown();

    // 丢弃未完成的任务与已排队的结果（换图、关窗口时调用）
    void Cancel();

    // 取消并等待工作线程松开它自己那份解码器。
    // 删除/重命名文件前必须调用：工作线程读同一个文件，句柄没放开会直接失败。
    void CancelAndWait(DWORD timeoutMs = 3000);

    // 规划：为 docW×docH 生成体积在预算内的 1/2 .. 1/2^maxLevel 各级。
    // 级别按由大到小生成（每级由上一级减半），最大的那级最贵，之后都是零头。
    void Plan(const std::wstring& path, UINT docW, UINT docH, int maxLevel);

    // UI 线程取一个已完成的级别
    bool Take(int& level, std::vector<BYTE>& pixels, UINT& width, UINT& height);

private:
    struct Result {
        int level = -1;
        UINT width = 0;
        UINT height = 0;
        std::vector<BYTE> pixels;
    };

    struct Job {
        std::wstring path;
        UINT docW = 0;
        UINT docH = 0;
        std::vector<int> levels;    // 由大到小（level 递增）生成，便于逐级减半复用
        bool pending = false;
    };

    static DWORD WINAPI ThreadMain(LPVOID param);
    void WorkerLoop();
    // 返回 false 表示任务被取消（换图/退出），调用方应尽快退出
    bool RunJob(const Job& job, unsigned generation);
    bool Push(int level, std::vector<BYTE>&& pixels, UINT width, UINT height);

    HWND hwnd_ = nullptr;
    HANDLE thread_ = nullptr;
    HANDLE wake_ = nullptr;
    CRITICAL_SECTION lock_{};
    bool lockReady_ = false;
    bool quit_ = false;
    bool busy_ = false;       // 工作线程正在处理任务（CancelAndWait 用它判断何时安全）
    unsigned generation_ = 0;

    Job job_{};
    std::vector<Result> results_;
};
