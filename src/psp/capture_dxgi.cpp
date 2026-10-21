/**
 * @file src/psp/capture_dxgi.cpp
 * @brief R3D PLAY / PSP: captura DXGI + redução por mipmaps na GPU + resample bilinear final na CPU.
 *
 * Fluxo por quadro: AcquireNextFrame -> copia para uma textura com cadeia de mips -> GenerateMips (filtro de caixa na GPU)
 * -> copia só o mip que ainda é >= ao tamanho do PSP para uma textura staging -> Map -> bilinear para o tamanho exato.
 * Em 1080p o mip 2 já é 480x270 (leitura de ~0,5 MB em vez de 8 MB).
 */
#ifdef _WIN32

  #include "capture_dxgi.h"

  #include <d3d11.h>
  #include <dxgi1_2.h>
  #include <wrl/client.h>
  #include <windows.h>

  #include <algorithm>
  #include <chrono>
  #include <cmath>
  #include <cstring>

using Microsoft::WRL::ComPtr;

namespace r3d::psp {
  using clk = std::chrono::steady_clock;

  struct desktop_capture_t::impl_t {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGIOutputDuplication> dup;
    ComPtr<ID3D11Texture2D> gpu_tex, staging;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<IDXGIOutput1> output;
    DXGI_OUTPUT_DESC odesc {};
    int W = 0, H = 0, mips = 1;
    int staging_mip = -1;
    std::vector<std::uint8_t> last;  // último mip lido (BGRA)
    int last_w = 0, last_h = 0;
    bool have_last = false;
    std::string err;
    double acc[3] = {0, 0, 0};
    int acc_n = 0;
    double shown[3] = {0, 0, 0};
    clk::time_point t_acc = clk::now();

    /// Falha no meio da captura: refaz a duplicação no próximo ciclo; se a GPU foi removida/reiniciada (driver, TDR), recria também o dispositivo.
    void drop(HRESULT hr) {
      dup.Reset();
      if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG) {
        staging.Reset();
        staging_mip = -1;
        gpu_tex.Reset();
        srv.Reset();
        ctx.Reset();
        dev.Reset();
        have_last = false;
      }
    }

    bool create() {
      dup.Reset();
      gpu_tex.Reset();
      staging.Reset();
      srv.Reset();
      ComPtr<IDXGIFactory1> factory;
      if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        err = "CreateDXGIFactory1 falhou";
        return false;
      }
      ComPtr<IDXGIAdapter1> adapter;
      ComPtr<IDXGIOutput> out;
      for (UINT a = 0; !out; a++) {
        ComPtr<IDXGIAdapter1> ad;
        if (factory->EnumAdapters1(a, &ad) == DXGI_ERROR_NOT_FOUND) {
          break;
        }
        for (UINT i = 0;; i++) {
          ComPtr<IDXGIOutput> o;
          if (ad->EnumOutputs(i, &o) == DXGI_ERROR_NOT_FOUND) {
            break;
          }
          DXGI_OUTPUT_DESC d;
          o->GetDesc(&d);
          if (d.AttachedToDesktop && d.DesktopCoordinates.left == 0 && d.DesktopCoordinates.top == 0) {  // tela principal
            out = o;
            adapter = ad;
            break;
          }
        }
      }
      if (!out) {
        err = "nenhuma tela principal encontrada";
        return false;
      }
      out->GetDesc(&odesc);
      W = odesc.DesktopCoordinates.right - odesc.DesktopCoordinates.left;
      H = odesc.DesktopCoordinates.bottom - odesc.DesktopCoordinates.top;
      if (!dev) {
        D3D_FEATURE_LEVEL fl;
        HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
        if (FAILED(hr)) {
          err = "D3D11CreateDevice falhou (0x" + std::to_string(static_cast<unsigned>(hr)) + ")";
          return false;
        }
      }
      if (FAILED(out.As(&output))) {
        err = "IDXGIOutput1 indisponivel";
        return false;
      }
      HRESULT hr = output->DuplicateOutput(dev.Get(), &dup);
      if (FAILED(hr)) {
        err = "DuplicateOutput falhou (0x" + std::to_string(static_cast<unsigned>(hr)) + "): sessao sem acesso a tela?";
        return false;
      }
      mips = 1;
      for (int m = std::max(W, H); m > 1; m >>= 1) {
        mips++;
      }
      D3D11_TEXTURE2D_DESC td {};
      td.Width = W;
      td.Height = H;
      td.MipLevels = 0;  // cadeia completa
      td.ArraySize = 1;
      td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      td.SampleDesc.Count = 1;
      td.Usage = D3D11_USAGE_DEFAULT;
      td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
      td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
      if (FAILED(dev->CreateTexture2D(&td, nullptr, &gpu_tex)) || FAILED(dev->CreateShaderResourceView(gpu_tex.Get(), nullptr, &srv))) {
        err = "textura com mipmaps indisponivel";
        return false;
      }
      staging_mip = -1;
      have_last = false;
      err.clear();
      return true;
    }

    bool ensure_staging(int mip) {
      if (staging && staging_mip == mip) {
        return true;
      }
      staging.Reset();
      D3D11_TEXTURE2D_DESC sd {};
      sd.Width = std::max(1, W >> mip);
      sd.Height = std::max(1, H >> mip);
      sd.MipLevels = 1;
      sd.ArraySize = 1;
      sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      sd.SampleDesc.Count = 1;
      sd.Usage = D3D11_USAGE_STAGING;
      sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      if (FAILED(dev->CreateTexture2D(&sd, nullptr, &staging))) {
        err = "textura staging falhou";
        return false;
      }
      staging_mip = mip;
      return true;
    }
  };

  desktop_capture_t::desktop_capture_t():
      p(std::make_unique<impl_t>()) {}

  desktop_capture_t::~desktop_capture_t() = default;

  bool desktop_capture_t::open() {
    return p->create();
  }

  int desktop_capture_t::width() const {
    return p->W;
  }

  int desktop_capture_t::height() const {
    return p->H;
  }

  const std::string &desktop_capture_t::error() const {
    return p->err;
  }

  void desktop_capture_t::timings(double out[3]) const {
    for (int i = 0; i < 3; i++) {
      out[i] = p->shown[i];
    }
  }

  // ---- cursor (a duplicação não o inclui): seta branca com contorno preto
  static void draw_cursor(std::uint8_t *rgb, int w, int h, int cx, int cy) {
    static const char *ARROW[] = {
      "X          ",
      "XX         ",
      "X.X        ",
      "X..X       ",
      "X...X      ",
      "X....X     ",
      "X.....X    ",
      "X......X   ",
      "X.......X  ",
      "X........X ",
      "X.....XXXXX",
      "X..X..X    ",
      "X.X X..X   ",
      "XX  X..X   ",
      "X    X..X  ",
      "     X..X  ",
      "      XX   ",
    };
    for (int y = 0; y < 17; y++) {
      for (int x = 0; x < 11; x++) {
        char c = ARROW[y][x];
        int px = cx + x, py = cy + y;
        if (c == ' ' || px < 0 || py < 0 || px >= w || py >= h) {
          continue;
        }
        std::uint8_t v = c == 'X' ? 0 : 255;
        std::uint8_t *d = rgb + (static_cast<std::size_t>(py) * w + px) * 3;
        d[0] = d[1] = d[2] = v;
      }
    }
  }

  bool desktop_capture_t::grab(int tw, int th, std::vector<std::uint8_t> &rgb, bool &changed, int timeout_ms) {
    auto &s = *p;
    changed = false;
    if (!s.dup && !s.create()) {
      return false;
    }
    auto t0 = clk::now();
    DXGI_OUTDUPL_FRAME_INFO info {};
    ComPtr<IDXGIResource> res;
    HRESULT hr = s.dup->AcquireNextFrame(timeout_ms, &info, &res);
    auto t1 = clk::now();
    bool got_image = false;
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
      // sem mudanca: reaproveita o ultimo
    } else if (hr == DXGI_ERROR_ACCESS_LOST) {
      s.dup.Reset();  // troca de modo, UAC, bloqueio: reabre no proximo ciclo
      return false;
    } else if (FAILED(hr)) {
      s.err = "AcquireNextFrame falhou";
      s.drop(hr);
      return false;
    } else {
      got_image = info.LastPresentTime.QuadPart != 0;
      if (got_image) {
        ComPtr<ID3D11Texture2D> frame;
        if (SUCCEEDED(res.As(&frame))) {
          s.ctx->CopySubresourceRegion(s.gpu_tex.Get(), 0, 0, 0, 0, frame.Get(), 0, nullptr);
        } else {
          got_image = false;
        }
      }
      s.dup->ReleaseFrame();
    }
    auto t2 = clk::now();
    if (got_image) {
      // GenerateMips + mip escolhido -> staging
      s.ctx->GenerateMips(s.srv.Get());
      int mip = 0;
      while (mip + 1 < s.mips && (s.W >> (mip + 1)) >= tw && (s.H >> (mip + 1)) >= th) {
        mip++;
      }
      if (!s.ensure_staging(mip)) {
        s.drop(s.dev ? s.dev->GetDeviceRemovedReason() : E_FAIL);
        return false;
      }
      s.ctx->CopySubresourceRegion(s.staging.Get(), 0, 0, 0, 0, s.gpu_tex.Get(), mip, nullptr);
      D3D11_MAPPED_SUBRESOURCE m;
      if (FAILED(s.ctx->Map(s.staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
        s.err = "Map falhou";
        s.drop(s.dev->GetDeviceRemovedReason());
        return false;
      }
      int bw = std::max(1, s.W >> mip), bh = std::max(1, s.H >> mip);
      s.last.resize(static_cast<std::size_t>(bw) * bh * 4);
      for (int y = 0; y < bh; y++) {
        std::memcpy(s.last.data() + static_cast<std::size_t>(y) * bw * 4, static_cast<const std::uint8_t *>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch, static_cast<std::size_t>(bw) * 4);
      }
      s.ctx->Unmap(s.staging.Get(), 0);
      s.last_w = bw;
      s.last_h = bh;
      s.have_last = true;
      changed = true;
    }
    auto t3 = clk::now();
    if (!s.have_last) {
      return false;
    }
    // bilinear do mip para o tamanho exato do PSP (so se mudou ou se o tamanho pedido mudou)
    rgb.resize(static_cast<std::size_t>(tw) * th * 3);
    const float sx = static_cast<float>(s.last_w) / tw, sy = static_cast<float>(s.last_h) / th;
    for (int y = 0; y < th; y++) {
      float fy = (y + 0.5f) * sy - 0.5f;
      int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, s.last_h - 1), y1 = std::min(y0 + 1, s.last_h - 1);
      float ty = std::clamp(fy - y0, 0.0f, 1.0f);
      for (int x = 0; x < tw; x++) {
        float fx = (x + 0.5f) * sx - 0.5f;
        int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, s.last_w - 1), x1 = std::min(x0 + 1, s.last_w - 1);
        float tx = std::clamp(fx - x0, 0.0f, 1.0f);
        const std::uint8_t *a = s.last.data() + (static_cast<std::size_t>(y0) * s.last_w + x0) * 4, *b = s.last.data() + (static_cast<std::size_t>(y0) * s.last_w + x1) * 4;
        const std::uint8_t *c = s.last.data() + (static_cast<std::size_t>(y1) * s.last_w + x0) * 4, *d = s.last.data() + (static_cast<std::size_t>(y1) * s.last_w + x1) * 4;
        std::uint8_t *o = rgb.data() + (static_cast<std::size_t>(y) * tw + x) * 3;
        for (int k = 0; k < 3; k++) {  // BGRA -> RGB
          float v = (a[2 - k] * (1 - tx) + b[2 - k] * tx) * (1 - ty) + (c[2 - k] * (1 - tx) + d[2 - k] * tx) * ty;
          o[k] = static_cast<std::uint8_t>(v + 0.5f);
        }
      }
    }
    CURSORINFO ci {};
    ci.cbSize = sizeof ci;
    if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING)) {
      int cx = static_cast<int>((ci.ptScreenPos.x - s.odesc.DesktopCoordinates.left) * static_cast<double>(tw) / s.W);
      int cy = static_cast<int>((ci.ptScreenPos.y - s.odesc.DesktopCoordinates.top) * static_cast<double>(th) / s.H);
      draw_cursor(rgb.data(), tw, th, cx, cy);
    }
    auto t4 = clk::now();
    auto ms = [](clk::time_point a, clk::time_point b) {
      return std::chrono::duration<double, std::milli>(b - a).count();
    };
    s.acc[0] += ms(t0, t1);
    s.acc[1] += ms(t1, t3);
    s.acc[2] += ms(t3, t4);
    s.acc_n++;
    if (clk::now() - s.t_acc >= std::chrono::seconds(1) && s.acc_n) {
      for (int i = 0; i < 3; i++) {
        s.shown[i] = s.acc[i] / s.acc_n;
        s.acc[i] = 0;
      }
      s.acc_n = 0;
      s.t_acc = clk::now();
    }
    (void) t2;
    return true;
  }
}  // namespace r3d::psp

#endif
