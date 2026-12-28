#pragma once
#include <windows.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <functional>
#include <map>
#include <tuple>
#include <wrl/client.h>
#include "../core/ink.hpp"

namespace pp {

using Microsoft::WRL::ComPtr;

std::wstring wide(std::string_view);
std::string narrow(std::wstring_view);

/// What all windows share. Everything on the graphics card is made again if the card resets.
class Graphics {
public:
    ComPtr<ID2D1Factory1> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1StrokeStyle> round;
    ComPtr<IDXGIFactory2> dxgi;
    ComPtr<IUnknown> d3d;
    ComPtr<ID2D1Device> device;
    ComPtr<IDCompositionDevice> dcomp;
    int generation = 0; // counts resets

    Graphics();
    void reset();
    IDWriteTextFormat* font(double size, Align, bool bold);
private:
    std::map<std::tuple<int, Align, bool>, ComPtr<IDWriteTextFormat>> fonts;
};

/// Finished ink, kept between frames.
struct Layer { ComPtr<ID2D1Bitmap1> bitmap; D2D1_SIZE_U size{}; };

class D2DPainter final : public Painter {
public:
    D2DPainter(Graphics&, ID2D1RenderTarget*, double scale, ID2D1DeviceContext* = nullptr, Layer* = nullptr);
    void fill(Rect, double radius, Color) override;
    void outline(Rect, double radius, double width, Color) override;
    void line(const Point*, size_t, double width, Color) override;
    void push(double dx, double dy, double k) override;
    void pop() override;
    void text(std::string_view, Rect, double size, Color, Align, bool bold) override;
    bool beginLayer(Rect) override;
    void endLayer() override;
private:
    Graphics& g;
    ID2D1RenderTarget* t;
    ID2D1DeviceContext* context;
    Layer* layer;
    ComPtr<ID2D1Image> window; // while drawing into the layer
    D2D1_RECT_F layerAt{};
    D2D1_MATRIX_3X2_F before{};
    std::vector<D2D1_MATRIX_3X2_F> stack;
    ComPtr<ID2D1SolidColorBrush> brush;
    ID2D1Brush* color(Color);
};

/// A window's picture, given straight to Windows' compositor: no copies, no waiting for the screen, and see-through where nothing is drawn.
class Surface {
public:
    Surface(Graphics& graphics, HWND h) : g(graphics), window(h) {}
    void paint(double scale, const std::function<void(Painter&, Size)>&);
private:
    Graphics& g;
    HWND window;
    int generation = -1;
    UINT width = 0, height = 0;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID2D1DeviceContext> context;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    Layer layer;
    void build();
};

/// The page as Windows' own picture format, for the clipboard. Empty if it failed.
std::vector<uint8_t> dib(Graphics&, const Page&);

} // namespace pp
