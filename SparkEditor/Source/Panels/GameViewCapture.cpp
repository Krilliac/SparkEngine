/**
 * @file GameViewCapture.cpp
 * @brief Capture the scene render target before overlays. Only the UI thread touches D3D11.
 */
#include "GameViewPanel.h"
#include "CinematicTimelineFiles.h"
#include "../Core/ProjectManager.h"
#include "Utils/FileUtils.h"
#include "Utils/SaveFileDurability.h"
#include "Engine/ECS/Components.h"
#include "SparkUI/Widgets.h"

#include <cmath>
#include <cstring>

namespace SparkEditor
{
    std::optional<CinematicCameraPose> GameViewPanel::CaptureCamera() const
    {
        if (!m_world)
        {
            return std::nullopt;
        }
        auto cameras = m_world->GetRegistry().view<::Transform, ::Camera>();
        std::optional<CinematicCameraPose> pose;
        for (auto id : cameras)
        {
            const auto& camera = cameras.get<::Camera>(id);
            if (!pose || camera.isMainCamera)
            {
                pose = CinematicCameraPose{
                    m_cameraPosX,  m_cameraPosY,
                    m_cameraPosZ,  m_cameraYaw,
                    m_cameraPitch, std::clamp(std::isfinite(camera.fov) ? camera.fov : 60.f, 10.f, 160.f)};
                if (camera.isMainCamera)
                {
                    break;
                }
            }
        }
        return pose;
    }

    // CLI exports own the frame pump. Docking a tab, restoring a workspace or
    // minimizing the window must not truncate a fixed-length offline render.
    void GameViewPanel::RenderQueuedTakeFrame()
    {
        if (!m_requestedTake.empty())
        {
            BeginCapture(m_requestedGif ? CaptureFormat::Gif : CaptureFormat::Mp4, true);
            m_requestedTake.clear();
        }
#ifdef _WIN32
        if (m_recording && !m_recorder.Status().accepting)
            StopCapture();
        if (m_recording && m_recorder.CanSubmit())
        {
            const bool rendered =
                RenderWorldToTexture(static_cast<int>(m_output.width), static_cast<int>(m_output.height));
            SubmitCaptureFrame(rendered);
        }
#endif
    }

    void GameViewPanel::StopCapture()
    {
        if (!m_recording)
        {
            return;
        }
        m_recorder.Stop(m_sequenceExport ? static_cast<double>(m_frame) / m_output.fps : -1.0);
        m_recording = false;
        m_sequenceExport.reset();
#ifdef _WIN32
        m_readback.Reset();
#endif
    }

    void GameViewPanel::BeginCapture(CaptureFormat format, bool sequence)
    {
        namespace fs = std::filesystem;
        m_captureError.clear();
        if (m_recorder.Status().active)
        {
            return;
        }
        const auto project = Spark::FileUtils::PathFromUtf8(ProjectManager::GetActiveProjectPath());
        std::error_code ec;
        const auto folder = project / "Captures";
        if (!project.is_absolute() || !fs::is_directory(project, ec) ||
            Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(folder))
        {
            m_captureError = "Open a local project with a writable Captures folder.";
            return;
        }
        if (!CaptureCamera())
        {
            m_captureError = "Add a Camera to the scene first.";
            return;
        }

        std::optional<CinematicTimeline> timeline;
        if (sequence && !m_requestedTake.empty())
        {
            timeline.emplace();
            if (!CinematicFiles::Load(project, m_requestedTake, *timeline, m_captureError))
            {
                return;
            }
        }
        else if (sequence && m_getTimeline)
        {
            timeline = m_getTimeline();
        }
        if (sequence && (!timeline || timeline->keys.empty()))
        {
            m_captureError = "Add camera keys in Cinematic Sequencer first.";
            return;
        }
        const bool gif = format == CaptureFormat::Gif;
        const bool png = format == CaptureFormat::Png;
        if (timeline && (!std::isfinite(timeline->duration) || timeline->duration < 0.1f ||
                         timeline->duration > (gif ? 15.f : 120.f)))
        {
            m_captureError =
                gif ? "Use a 0.1 to 15 second sequence for GIF." : "Use a 0.1 to 120 second sequence for video.";
            return;
        }
        fs::create_directories(folder, ec);
        if (ec || Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(folder))
        {
            m_captureError = "Could not create Captures in this project.";
            return;
        }
        const auto stamp =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        m_output = {};
        m_output.format = format;
        m_output.projectRoot = project;
        m_output.output = folder / ("Spark-" + std::to_string(stamp) + (gif ? ".gif" : png ? ".png" : ".mp4"));
        m_output.width = gif ? 640u : 1280u;
        m_output.height = gif ? 360u : 720u;
#ifdef _WIN32
        if (!timeline && m_renderTextureWidth > 0 && m_renderTextureHeight > 0)
        {
            const auto fit =
                [limit = m_output.width, longest = std::max(m_renderTextureWidth, m_renderTextureHeight)](int side)
            { return std::max(2u, (static_cast<uint32_t>(side) * limit / static_cast<uint32_t>(longest)) & ~1u); };
            m_output.width = fit(m_renderTextureWidth);
            m_output.height = fit(m_renderTextureHeight);
        }
#endif
        m_output.fps = gif ? 15u : 30u;
        if (timeline && std::isfinite(timeline->fps) && !gif)
        {
            m_output.fps = static_cast<uint32_t>(std::round(std::clamp(timeline->fps, 1.f, 60.f)));
        }
        m_output.maxSeconds = timeline ? timeline->duration : gif ? 15.0 : png ? 1.0 : 120.0;
        if (timeline)
        {
            // Round the duration up to a frame boundary, allowing for float key times.
            m_output.expectedFrames = static_cast<uint64_t>(std::ceil(m_output.maxSeconds * m_output.fps - 0.0005));
            m_output.maxSeconds = static_cast<double>(m_output.expectedFrames) / m_output.fps;
        }
        if (timeline && !gif)
        {
            for (const auto& cue : timeline->cues)
            {
                m_output.cues.push_back({cue.time, cue.name, cue.path});
            }
        }
        if (!m_recorder.Start(m_output))
        {
            m_captureError = m_recorder.Status().error;
            if (m_captureError.empty())
            {
                m_captureError = "Could not start the encoder.";
            }
            return;
        }
        m_recording = true;
        m_frame = 0;
        m_sequenceExport = std::move(timeline);
        m_beginRecording = std::chrono::steady_clock::now();
    }

    void GameViewPanel::CaptureControls()
    {
        const auto status = m_recorder.Status();
        if (m_recording && !status.accepting)
        {
            StopCapture();
        }
        ImGui::SameLine();
        if (status.active)
        {
            if (status.accepting && ImGui::Button("Stop capture"))
            {
                StopCapture();
            }
            ImGui::SameLine();
            ImGui::Text("%s  %llu frames", status.accepting ? "Recording" : "Finishing",
                        static_cast<unsigned long long>(status.written));
        }
        else if (ImGui::Button("Capture"))
        {
            ImGui::OpenPopup("Capture scene");
        }
        if (ImGui::BeginPopup("Capture scene"))
        {
#ifdef _WIN32
            ImGui::TextUnformatted("Game View without editor overlays");
            ImGui::TextUnformatted("Keep this tab visible. Files go to the project's Captures folder.");
            const auto option = [this](const char* label, CaptureFormat format, bool sequence)
            {
                if (ImGui::MenuItem(label))
                    BeginCapture(format, sequence);
            };
            option("Screenshot  /  PNG", CaptureFormat::Png, false);
            option("Record view  /  GIF, up to 15 s", CaptureFormat::Gif, false);
            option("Record view  /  MP4, silent, up to 2 min", CaptureFormat::Mp4, false);
            ImGui::Separator();
            ImGui::TextUnformatted("Render camera keys from Cinematic Sequencer");
            option("Export sequence  /  GIF, 640 x 360", CaptureFormat::Gif, true);
            option("Export sequence  /  MP4 with WAV cues, 1280 x 720", CaptureFormat::Mp4, true);
#else
            ImGui::TextUnformatted("Scene recording requires the Windows D3D11 Game View.");
#endif
            ImGui::EndPopup();
        }
    }

    void GameViewPanel::CaptureMessage()
    {
        const auto status = m_recorder.Status();
        if (status.active)
        {
            return;
        }
        const auto& problem = !m_captureError.empty() ? m_captureError : status.error;
        if (!problem.empty())
        {
            ImGui::TextWrapped("%s", problem.c_str());
        }
        else if (status.succeeded)
        {
            ImGui::TextWrapped(
                "Saved Captures/%s  |  %llu frames, %llu dropped", status.output.filename().string().c_str(),
                static_cast<unsigned long long>(status.written), static_cast<unsigned long long>(status.dropped));
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Click to copy the file path");
            }
            if (ImGui::IsItemClicked())
            {
                const auto utf8 = status.output.u8string();
                ImGui::SetClipboardText(reinterpret_cast<const char*>(utf8.c_str()));
            }
        }
    }

#ifdef _WIN32
    void GameViewPanel::SubmitCaptureFrame(bool rendered)
    {
        if (!m_recording)
            return;
        if (!rendered || !m_renderTarget || !m_context || !m_device)
        {
            m_captureError = "Capture stopped. Check the scene Camera and renderer.";
            StopCapture();
            return;
        }
        using Clock = std::chrono::steady_clock;
        const double elapsed = std::chrono::duration<double>(Clock::now() - m_beginRecording).count();
        const double scheduled = static_cast<double>(m_frame) / m_output.fps;
        if (!m_sequenceExport && elapsed >= m_output.maxSeconds && m_frame)
        {
            StopCapture();
            return;
        }
        if ((!m_sequenceExport && elapsed < scheduled) || !m_recorder.CanSubmit())
            return;

        D3D11_TEXTURE2D_DESC desc{};
        m_renderTarget->GetDesc(&desc);
        if (desc.Width != m_output.width || desc.Height != m_output.height ||
            desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM || desc.SampleDesc.Count != 1)
        {
            m_captureError = "Capture stopped because the render target changed.";
            StopCapture();
            return;
        }
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.BindFlags = 0;
        desc.MiscFlags = 0;
        if (!m_readback && FAILED(m_device->CreateTexture2D(&desc, nullptr, m_readback.GetAddressOf())))
        {
            m_captureError = "Could not allocate a frame for capture.";
            StopCapture();
            return;
        }
        const size_t stride = static_cast<size_t>(desc.Width) * 4;
        std::vector<uint8_t> bytes(stride * desc.Height);
        m_context->CopyResource(m_readback.Get(), m_renderTarget.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_readback.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        {
            m_captureError = "Could not read the camera image.";
            StopCapture();
            return;
        }
        const auto* src = static_cast<const uint8_t*>(mapped.pData);
        for (size_t y = 0; y < desc.Height; ++y)
            std::memcpy(bytes.data() + y * stride, src + y * mapped.RowPitch, stride);
        m_context->Unmap(m_readback.Get(), 0);
        const double time = m_sequenceExport ? scheduled : m_frame ? elapsed : 0.0;
        if (!m_recorder.Submit(std::move(bytes), time))
            return;
        ++m_frame;
        if (m_sequenceExport && m_frame >= m_output.expectedFrames)
            StopCapture();
        else if (!m_sequenceExport)
            m_frame = std::max(m_frame, static_cast<uint64_t>(elapsed * m_output.fps) + 1);
    }
#endif
} // namespace SparkEditor
