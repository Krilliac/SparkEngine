#include "CaptureWriter.h"

#ifdef _WIN32
#include <wincodec.h>
#include <algorithm>

#ifdef _MSC_VER
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")
#endif

namespace SparkEditor::Capture
{
    namespace
    {
        void EnableLoop(IWICBitmapEncoder* encoder)
        {
            ComPtr<IWICMetadataQueryWriter> metadata;
            Check(encoder->GetMetadataQueryWriter(&metadata), "Open GIF application metadata");
            BYTE application[] = "NETSCAPE2.0";
            BYTE loop[] = {3, 1, 0, 0}; // Three-byte sub-block, repeat indefinitely.
            PROPVARIANT tag{};
            tag.vt = VT_VECTOR | VT_UI1;
            tag.caub = {sizeof(application) - 1, application};
            Check(metadata->SetMetadataByName(L"/appext/Application", &tag), "Set GIF application");
            tag.caub = {sizeof(loop), loop};
            Check(metadata->SetMetadataByName(L"/appext/Data", &tag), "Set GIF loop");
        }

        class ImageWriter final : public Writer
        {
          public:
            ImageWriter(const CaptureSettings& settings, const std::filesystem::path& file)
                : m_width(settings.width), m_height(settings.height), m_gif(settings.format == CaptureFormat::Gif)
            {
                Check(
                    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_factory)),
                    "Start Windows Imaging Component");
                Check(m_factory->CreateStream(&m_stream), "Create image stream");
                Check(m_stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE), "Open image file");
                Check(m_factory->CreateEncoder(m_gif ? GUID_ContainerFormatGif : GUID_ContainerFormatPng, nullptr,
                                               &m_encoder),
                      "Create image encoder");
                Check(m_encoder->Initialize(m_stream.Get(), WICBitmapEncoderNoCache), "Start image encoder");
                if (m_gif)
                {
                    EnableLoop(m_encoder.Get());
                }
            }

            void Write(std::vector<std::uint8_t>& pixels, std::int64_t, std::int64_t end) override
            {
                // Game View is a composited, opaque surface. Its render target alpha may be undefined.
                for (std::size_t i = 0; i < pixels.size(); i += 4)
                {
                    std::swap(pixels[i], pixels[i + 2]);
                    pixels[i + 3] = 255;
                }
                ComPtr<IWICBitmapFrameEncode> frame;
                Check(m_encoder->CreateNewFrame(&frame, nullptr), "Create image frame");
                Check(frame->Initialize(nullptr), "Initialize image frame");
                Check(frame->SetSize(m_width, m_height), "Set image dimensions");
                const auto& expected = m_gif ? GUID_WICPixelFormat8bppIndexed : GUID_WICPixelFormat32bppBGRA;
                auto format = expected;
                Check(frame->SetPixelFormat(&format), "Set image pixel format");
                if (format != expected)
                {
                    throw std::runtime_error("Unexpected image encoder pixel format");
                }
                if (m_gif)
                {
                    WriteGifFrame(frame.Get(), pixels, end);
                }
                else
                {
                    Check(frame->WritePixels(m_height, m_width * 4, static_cast<UINT>(pixels.size()), pixels.data()),
                          "Write PNG pixels");
                }
                Check(frame->Commit(), "Commit image frame");
            }

            void Finish() override { Check(m_encoder->Commit(), "Finalize image"); }

          private:
            void WriteGifFrame(IWICBitmapFrameEncode* frame, std::vector<std::uint8_t>& pixels, std::int64_t end)
            {
                // Round absolute endpoints, so 15 fps alternates 6 and 7 centiseconds without drift.
                constexpr auto ticksPerCs = TicksPerSecond / 100;
                const auto endCs = (end + ticksPerCs / 2) / ticksPerCs;
                const auto delay = std::max<std::int64_t>(2, endCs - m_elapsedCs);
                m_elapsedCs += delay;
                ComPtr<IWICMetadataQueryWriter> metadata;
                Check(frame->GetMetadataQueryWriter(&metadata), "Open GIF frame metadata");
                PROPVARIANT value{};
                value.vt = VT_UI2;
                value.uiVal = static_cast<USHORT>(delay);
                Check(metadata->SetMetadataByName(L"/grctlext/Delay", &value), "Set GIF frame duration");

                ComPtr<IWICBitmap> source;
                Check(m_factory->CreateBitmapFromMemory(m_width, m_height, GUID_WICPixelFormat32bppBGRA, m_width * 4,
                                                        static_cast<UINT>(pixels.size()), pixels.data(), &source),
                      "Create GIF source");
                ComPtr<IWICPalette> palette;
                Check(m_factory->CreatePalette(&palette), "Create GIF palette");
                Check(palette->InitializeFromBitmap(source.Get(), 256, FALSE), "Quantize GIF colors");
                Check(frame->SetPalette(palette.Get()), "Set GIF palette");
                ComPtr<IWICFormatConverter> converter;
                Check(m_factory->CreateFormatConverter(&converter), "Create GIF converter");
                Check(converter->Initialize(source.Get(), GUID_WICPixelFormat8bppIndexed, WICBitmapDitherTypeNone,
                                            palette.Get(), 0, WICBitmapPaletteTypeCustom),
                      "Index GIF colors");
                Check(frame->WriteSource(converter.Get(), nullptr), "Write GIF pixels");
            }

            UINT m_width;
            UINT m_height;
            bool m_gif;
            std::int64_t m_elapsedCs = 0;
            ComPtr<IWICImagingFactory> m_factory;
            ComPtr<IWICStream> m_stream;
            ComPtr<IWICBitmapEncoder> m_encoder;
        };
    } // namespace

    std::unique_ptr<Writer> OpenImage(const CaptureSettings& settings, const std::filesystem::path& file)
    {
        return std::make_unique<ImageWriter>(settings, file);
    }
} // namespace SparkEditor::Capture
#endif
