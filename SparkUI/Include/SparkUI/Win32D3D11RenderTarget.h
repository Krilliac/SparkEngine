/**
 * @file Win32D3D11RenderTarget.h
 * @brief Shared Win32 + D3D11 backbuffer RTV validation and lazy recreation gate for Spark UI hosts.
 *
 * Used by SparkEditor and SparkLauncher so minimized/zero-area windows and transient
 * ResizeBuffers failures skip frame draw/present cleanly instead of binding a null RTV.
 */

#pragma once

#ifdef _WIN32

#include <d3d11.h>
#include <dxgi.h>
#include <windows.h>

namespace Spark::Ui
{
    /**
     * @brief Ensure @p ioRtv is non-null when @p hwnd is visible, non-iconic, and has non-zero client area.
     *
     * If @p ioRtv is already valid, returns true immediately. Otherwise queries `IsIconic(hwnd)`
     * and `GetClientRect(hwnd)`, attempts `GetBuffer(0)` + `CreateRenderTargetView`, and falls
     * back once to `ResizeBuffers` at the live client dimensions before retrying RTV creation.
     */
    inline bool TryEnsureWin32D3D11RenderTarget(HWND hwnd, IDXGISwapChain* swapChain, ID3D11Device* device,
                                                ID3D11RenderTargetView*& ioRtv, int* outWidth = nullptr,
                                                int* outHeight = nullptr) noexcept
    {
        if (ioRtv != nullptr)
        {
            return true;
        }
        if (hwnd == nullptr || IsIconic(hwnd) != FALSE || swapChain == nullptr || device == nullptr)
        {
            return false;
        }

        RECT client{};
        if (GetClientRect(hwnd, &client) == FALSE)
        {
            return false;
        }
        const int clientW = static_cast<int>(client.right - client.left);
        const int clientH = static_cast<int>(client.bottom - client.top);
        if (clientW <= 0 || clientH <= 0)
        {
            return false;
        }

        auto tryCreateFromBackBuffer = [&]() noexcept -> bool
        {
            ID3D11Texture2D* backBuffer = nullptr;
            const HRESULT hrBuf = swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
            if (FAILED(hrBuf) || backBuffer == nullptr)
            {
                return false;
            }
            const HRESULT hrRtv = device->CreateRenderTargetView(backBuffer, nullptr, &ioRtv);
            backBuffer->Release();
            return SUCCEEDED(hrRtv) && ioRtv != nullptr;
        };

        if (!tryCreateFromBackBuffer())
        {
            if (SUCCEEDED(swapChain->ResizeBuffers(0, static_cast<UINT>(clientW), static_cast<UINT>(clientH),
                                                   DXGI_FORMAT_UNKNOWN, 0)))
            {
                (void)tryCreateFromBackBuffer();
            }
        }

        if (ioRtv != nullptr)
        {
            if (outWidth != nullptr)
            {
                *outWidth = clientW;
            }
            if (outHeight != nullptr)
            {
                *outHeight = clientH;
            }
            return true;
        }
        return false;
    }
} // namespace Spark::Ui

#endif // _WIN32
