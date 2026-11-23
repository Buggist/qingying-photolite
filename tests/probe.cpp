// 探针：验证 MinGW-w64 下 Direct2D / DirectWrite / WIC 的 C++ 接口与链接是否可用
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <cstdio>

// MinGW 的 libdwrite.a 未导出该 GUID，手动定义（值与系统头文件一致）
static const IID kIID_IDWriteFactory = {
    0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

int main() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    printf("CoInitializeEx hr=%08lx\n", (unsigned long)hr);

    ID2D1Factory* d2d = nullptr;
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_ID2D1Factory, nullptr, (void**)&d2d);
    printf("D2D1CreateFactory hr=%08lx  ptr=%p\n", (unsigned long)hr, (void*)d2d);

    IDWriteFactory* dw = nullptr;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIID_IDWriteFactory, (IUnknown**)&dw);
    printf("DWriteCreateFactory hr=%08lx  ptr=%p\n", (unsigned long)hr, (void*)dw);

    IWICImagingFactory* wic = nullptr;
    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IWICImagingFactory, (void**)&wic);
    printf("CoCreateInstance WIC hr=%08lx  ptr=%p\n", (unsigned long)hr, (void*)wic);

    // 用探针窗口建一个 HwndRenderTarget，验证窗口渲染路径
    if (d2d) {
        HWND hwnd = CreateWindowExW(0, L"STATIC", L"probe", WS_OVERLAPPEDWINDOW,
                                    0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        printf("hwnd=%p\n", (void*)hwnd);
        ID2D1HwndRenderTarget* rt = nullptr;
        D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
        D2D1_HWND_RENDER_TARGET_PROPERTIES hwp = D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(320, 240));
        hr = d2d->CreateHwndRenderTarget(rtp, hwp, &rt);
        printf("CreateHwndRenderTarget hr=%08lx  ptr=%p\n", (unsigned long)hr, (void*)rt);
        if (rt) {
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(D2D1::ColorF::Black));
            hr = rt->EndDraw();
            printf("BeginDraw/EndDraw hr=%08lx\n", (unsigned long)hr);
            rt->Release();
        }
        DestroyWindow(hwnd);
    }

    if (wic) {
        // 验证缩放器（用于 mipmap 降采样）
        IWICBitmap* bmp = nullptr;
        hr = wic->CreateBitmap(64, 64, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp);
        printf("CreateBitmap hr=%08lx\n", (unsigned long)hr);
        if (bmp) {
            IWICBitmapScaler* scaler = nullptr;
            hr = wic->CreateBitmapScaler(&scaler);
            if (SUCCEEDED(hr)) {
                hr = scaler->Initialize(bmp, 16, 16, WICBitmapInterpolationModeFant);
                printf("Scaler Initialize hr=%08lx\n", (unsigned long)hr);
                scaler->Release();
            }
            bmp->Release();
        }
        wic->Release();
    }

    if (dw) dw->Release();
    if (d2d) d2d->Release();
    CoUninitialize();
    printf("OK\n");
    return 0;
}
