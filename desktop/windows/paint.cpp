#include "paint.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <stdexcept>
#include <wincodec.h>

namespace pp {

static void must(HRESULT r) { if (FAILED(r)) throw std::runtime_error("graphics"); }

std::wstring wide(std::string_view s) {
    std::wstring out(size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0)), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()));
    return out;
}
std::string narrow(std::wstring_view s) {
    std::string out(size_t(WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr)), 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()), nullptr, nullptr);
    return out;
}

// Graphics

Graphics::Graphics() {
    must(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, reinterpret_cast<void**>(d2d.GetAddressOf())));
    must(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())));
    const auto caps = D2D1_CAP_STYLE_ROUND;
    must(d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(caps, caps, caps, D2D1_LINE_JOIN_ROUND), nullptr, 0, static_cast<ID2D1StrokeStyle**>(round.GetAddressOf())));
    reset();
}

void Graphics::reset() {
    generation++;
    ComPtr<ID3D11Device> d;
    HRESULT r = E_FAIL;
    for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) { // WARP draws on the processor, for computers without a usable card
        r = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, d.ReleaseAndGetAddressOf(), nullptr, nullptr);
        if (SUCCEEDED(r)) break;
    }
    must(r);
    ComPtr<IDXGIDevice1> dx;
    ComPtr<IDXGIAdapter> adapter;
    must(d.As(&dx));
    dx->SetMaximumFrameLatency(1);
    must(dx->GetAdapter(&adapter));
    must(adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(dxgi.ReleaseAndGetAddressOf())));
    must(d2d->CreateDevice(dx.Get(), device.ReleaseAndGetAddressOf()));
    must(DCompositionCreateDevice(dx.Get(), __uuidof(IDCompositionDevice), reinterpret_cast<void**>(dcomp.ReleaseAndGetAddressOf())));
    d3d = d;
}

IDWriteTextFormat* Graphics::font(double size, Align align, bool bold) {
    auto& f = fonts[{int(size * 10), align, bold}];
    if (!f) {
        must(dwrite->CreateTextFormat(L"Segoe UI", nullptr, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, float(size), L"", &f));
        f->SetTextAlignment(align == Align::left ? DWRITE_TEXT_ALIGNMENT_LEADING : align == Align::center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    return f.Get();
}

// D2DPainter

D2DPainter::D2DPainter(Graphics& graphics, ID2D1RenderTarget* target, double scale, ID2D1DeviceContext* c, Layer* l) : g(graphics), t(target), context(c), layer(l) {
    t->SetTransform(D2D1::Matrix3x2F::Scale(float(scale), float(scale)));
    // Coloured edges on letters go wrong over see-through parts.
    t->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    must(t->CreateSolidColorBrush(D2D1::ColorF(0), &brush));
}

ID2D1Brush* D2DPainter::color(Color c) { brush->SetColor(D2D1::ColorF(float(c.r), float(c.g), float(c.b), float(c.a))); return brush.Get(); }
static D2D1_RECT_F rect(Rect r) { return D2D1::RectF(float(r.x), float(r.y), float(r.x + r.w), float(r.y + r.h)); }
static D2D1_ROUNDED_RECT rounded(Rect r, double radius) { const float v = float(std::min({radius, r.w / 2, r.h / 2})); return D2D1::RoundedRect(rect(r), v, v); }

void D2DPainter::fill(Rect r, double radius, Color c) {
    if (radius > 0) return t->FillRoundedRectangle(rounded(r, radius), color(c));
    if (radius == 0) return t->FillRectangle(rect(r), color(c));
    t->PushAxisAlignedClip(rect(r), D2D1_ANTIALIAS_MODE_ALIASED);
    t->Clear(D2D1::ColorF(float(c.r), float(c.g), float(c.b), float(c.a)));
    t->PopAxisAlignedClip();
}
void D2DPainter::outline(Rect r, double radius, double width, Color c) { t->DrawRoundedRectangle(rounded(r, radius), color(c), float(width)); }

void D2DPainter::line(const Point* p, size_t n, double width, Color c) {
    auto at = [&](size_t i) { return D2D1::Point2F(float(p[i].x), float(p[i].y)); };
    if (n == 2) return t->DrawLine(at(0), at(1), color(c), float(width), g.round.Get());
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(g.d2d->CreatePathGeometry(static_cast<ID2D1PathGeometry**>(path.GetAddressOf()))) || FAILED(path->Open(&sink))) return;
    sink->BeginFigure(at(0), D2D1_FIGURE_BEGIN_HOLLOW);
    for (size_t i = 1; i < n; i++) sink->AddLine(at(i));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (SUCCEEDED(sink->Close())) t->DrawGeometry(path.Get(), color(c), float(width), g.round.Get());
}

void D2DPainter::push(double dx, double dy, double k) {
    D2D1_MATRIX_3X2_F now;
    t->GetTransform(&now);
    stack.push_back(now);
    t->SetTransform(D2D1::Matrix3x2F::Scale(float(k), float(k)) * D2D1::Matrix3x2F::Translation(float(dx), float(dy)) * *D2D1::Matrix3x2F::ReinterpretBaseType(&now));
}
void D2DPainter::pop() { t->SetTransform(stack.back()); stack.pop_back(); }

void D2DPainter::text(std::string_view s, Rect r, double size, Color c, Align align, bool bold) {
    const auto w = wide(s);
    t->DrawText(w.data(), UINT32(w.size()), g.font(size, align, bold), rect(r), color(c));
}

bool D2DPainter::beginLayer(Rect r) {
    context->GetTransform(&before);
    const float k = before._11;
    layerAt.left = std::round(float(r.x) * k);
    layerAt.top = std::round(float(r.y) * k);
    const auto size = D2D1::SizeU(UINT32(std::max(1.0, std::round(r.w * k))), UINT32(std::max(1.0, std::round(r.h * k))));
    layerAt.right = layerAt.left + float(size.width);
    layerAt.bottom = layerAt.top + float(size.height);
    const bool kept = layer->bitmap && layer->size.width == size.width && layer->size.height == size.height;
    if (!kept) {
        must(context->CreateBitmap(size, nullptr, 0, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                                   layer->bitmap.ReleaseAndGetAddressOf()));
        layer->size = size;
    }
    context->GetTarget(&window);
    context->SetTarget(layer->bitmap.Get());
    context->SetTransform(D2D1::Matrix3x2F::Scale(k, k));
    return kept;
}

void D2DPainter::endLayer() {
    context->SetTarget(window.Get());
    window.Reset();
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->DrawBitmap(layer->bitmap.Get(), &layerAt, 1, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    context->SetTransform(before);
}

// Surface

void Surface::build() {
    context.Reset();
    layer = {};
    visual.Reset();
    target.Reset();
    chain.Reset();
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = width;
    d.Height = height;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.Scaling = DXGI_SCALING_STRETCH;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    must(g.dxgi->CreateSwapChainForComposition(g.d3d.Get(), &d, nullptr, &chain));
    must(g.device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context));
    context->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    must(g.dcomp->CreateTargetForHwnd(window, TRUE, &target));
    must(g.dcomp->CreateVisual(&visual));
    must(visual->SetContent(chain.Get()));
    must(target->SetRoot(visual.Get()));
    must(g.dcomp->Commit());
    generation = g.generation;
}

void Surface::paint(double scale, const std::function<void(Painter&, Size)>& draw) {
    RECT r;
    GetClientRect(window, &r);
    if (r.right <= 0 || r.bottom <= 0) return;
    for (int attempt = 0; attempt < 2; attempt++) {
        try {
            const bool resized = width != UINT(r.right) || height != UINT(r.bottom);
            width = UINT(r.right);
            height = UINT(r.bottom);
            if (generation != g.generation) build();
            else if (resized) must(chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0));
            ComPtr<IDXGISurface> back;
            ComPtr<ID2D1Bitmap1> bitmap;
            must(chain->GetBuffer(0, __uuidof(IDXGISurface), reinterpret_cast<void**>(back.GetAddressOf())));
            must(context->CreateBitmapFromDxgiSurface(back.Get(), D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &bitmap));
            context->SetTarget(bitmap.Get());
            context->BeginDraw();
            context->SetTransform(D2D1::Matrix3x2F::Identity());
            context->Clear(D2D1::ColorF(0, 0, 0, 0));
            D2DPainter p(g, context.Get(), scale, context.Get(), &layer);
            draw(p, {width / scale, height / scale});
            const HRESULT drawn = context->EndDraw();
            context->SetTarget(nullptr);
            must(drawn);
            must(chain->Present(0, 0)); // a newer frame replaces one not shown yet
            return;
        } catch (const std::runtime_error&) { // the graphics card was reset or removed: start over once, later frames try again
            if (context) context->SetTarget(nullptr);
            generation = -1;
            try { g.reset(); } catch (const std::runtime_error&) { return; }
        }
    }
}

std::vector<uint8_t> dib(Graphics& g, const Page& page) {
    const UINT w = UINT(page.size.w), h = UINT(page.size.h);
    std::vector<uint8_t> out(sizeof(BITMAPINFOHEADER) + size_t(w) * h * 4);
    try {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICBitmap> bitmap;
        ComPtr<ID2D1RenderTarget> target;
        must(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
        must(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap));
        must(g.d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), 96, 96), &target));
        target->BeginDraw();
        { D2DPainter p(g, target.Get(), 1); drawPage(p, page); }
        must(target->EndDraw());
        std::vector<uint8_t> pixels(size_t(w) * h * 4);
        must(bitmap->CopyPixels(nullptr, w * 4, UINT(pixels.size()), pixels.data()));
        BITMAPINFOHEADER head{};
        head.biSize = sizeof head;
        head.biWidth = LONG(w);
        head.biHeight = LONG(h); // bottom row first: some programs don't read it the other way round
        head.biPlanes = 1;
        head.biBitCount = 32;
        head.biSizeImage = DWORD(pixels.size());
        std::memcpy(out.data(), &head, sizeof head);
        for (UINT y = 0; y < h; y++) std::memcpy(out.data() + sizeof head + size_t(h - 1 - y) * w * 4, pixels.data() + size_t(y) * w * 4, size_t(w) * 4);
    } catch (const std::runtime_error&) { out.clear(); }
    return out;
}

} // namespace pp
