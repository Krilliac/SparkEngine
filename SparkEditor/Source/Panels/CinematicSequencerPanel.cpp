/**
 * @file CinematicSequencerPanel.cpp
 * @brief Game View camera, shot and sound cue authoring.
 */
#include "CinematicSequencerPanel.h"
#include "../Core/EditorIcons.h"
#include "CinematicTimelineFiles.h"
#include "SparkUI/Runtime.h"
#include <imgui.h>
#include "CinematicAudioPreview.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#endif

namespace SparkEditor
{
    namespace Ui = Spark::Ui;

    CinematicSequencerPanel::CinematicSequencerPanel()
        : EditorPanel("Cinematic Sequencer", "cinematic_sequencer_panel"),
          m_audio(std::make_unique<CinematicAudioPreview>())
    {
        SetIcon(ICON_FA_FILM);
    }

    CinematicSequencerPanel::~CinematicSequencerPanel()
    {
        try
        {
            Stop();
        }
        catch (...)
        {
            std::fputs("Cinematic sequencer could not finish stopping the preview during teardown.\n", stderr);
        }
    }

    bool CinematicSequencerPanel::Initialize()
    {
        SetSize(Ui::Px(530), Ui::Px(610));
        m_isInitialized = true;
        return true;
    }

    void CinematicSequencerPanel::SetCameraCallbacks(Capture capture, Preview preview)
    {
        Stop();
        m_capture = std::move(capture);
        m_preview = std::move(preview);
    }

    void CinematicSequencerPanel::SetProjectRoot(const std::filesystem::path& directory)
    {
        if (directory != m_projectRoot)
        {
            ResetForProject(directory);
        }
    }

    void CinematicSequencerPanel::ResetForProject(const std::filesystem::path& directory)
    {
        m_openPending = false;
        m_loop = false;
        m_tempest = {};
        m_environment = {};
        m_environmentStatus.clear();
        std::snprintf(m_environmentPath, sizeof(m_environmentPath), "Environment.sparkenv");
#ifndef _WIN32
        std::snprintf(m_presetPath, sizeof(m_presetPath), "Tempest.preset");
#endif
        ResetTake();
        m_projectRoot = directory;
    }

    void CinematicSequencerPanel::Shutdown()
    {
        Stop();
        m_capture = {};
        m_preview = {};
        EditorPanel::Shutdown();
    }

    void CinematicSequencerPanel::Stop()
    {
        m_audio->Stop();
        m_playing = m_paused = false;
        m_time = 0;
        if (m_previewing && m_preview)
        {
            m_preview(std::nullopt);
        }
        m_previewing = false;
    }

    void CinematicSequencerPanel::ResetTake()
    {
        Stop();
        m_timeline = {};
        m_status.clear();
        m_selectedKey = -1;
        SelectCue(-1);
        std::snprintf(m_take, sizeof(m_take), "Take 1");
        SetModified(false);
    }

    void CinematicSequencerPanel::PublishCamera()
    {
        if (!m_preview)
        {
            return;
        }
        auto pose = m_timeline.Sample(m_time);
        if (pose || m_previewing)
        {
            m_preview(pose);
        }
        m_previewing = pose.has_value();
    }

    void CinematicSequencerPanel::Scrub(float time)
    {
        if (!std::isfinite(time))
        {
            return;
        }
        m_audio->Stop();
        m_playing = m_paused = false;
        m_time = std::clamp(time, 0.0f, m_timeline.duration);
        PublishCamera();
    }

    void CinematicSequencerPanel::PlayCue(const CinematicAudioCue& cue)
    {
        const auto path = CinematicFiles::ResolveWave(m_projectRoot, cue.path);
        if (!path || !m_audio->Play(*path))
        {
            m_status = "Cannot preview WAV cue: " + cue.name;
        }
    }

    void CinematicSequencerPanel::TogglePlay()
    {
        if (m_playing || m_paused)
        {
            if (!m_audio->SetPaused(m_playing))
            {
                m_status = "A WAV voice could not pause or resume.";
            }
            m_paused = m_playing;
            m_playing = !m_playing;
            return;
        }
        m_audio->Stop();
        if (m_time >= m_timeline.duration)
        {
            m_time = 0;
        }
        m_playing = true;
        PublishCamera();
        m_timeline.VisitCues(m_time, m_time, true, [&](const auto& cue) { PlayCue(cue); });
    }

    void CinematicSequencerPanel::Update(float deltaTime)
    {
        if (!IsVisible())
        {
            Stop();
            return;
        }
        m_audio->Update();
        if (!m_playing || !std::isfinite(deltaTime) || deltaTime <= 0)
        {
            return;
        }

        const float next = m_time + deltaTime;
        if (next >= m_timeline.duration)
        {
            if (!m_loop)
            {
                Stop();
                return;
            }
            // After a frame hitch, skip complete, inaudible loops instead of queuing their audio.
            m_audio->Stop();
            m_time = std::fmod(next, m_timeline.duration);
            m_timeline.VisitCues(0, m_time, true, [&](const auto& cue) { PlayCue(cue); });
        }
        else
        {
            m_timeline.VisitCues(m_time, next, false, [&](const auto& cue) { PlayCue(cue); });
            m_time = next;
        }
        PublishCamera();
    }

    void CinematicSequencerPanel::Render()
    {
        if (!IsVisible())
        {
            Stop();
            return;
        }
        if (BeginPanel())
        {
            RenderFiles();
            ImGui::Separator();
            RenderTransport();
            RenderTimeline();
            ImGui::Separator();
            RenderCamera();
            ImGui::Separator();
            RenderAudio();
            RenderTempestPreset();
            RenderEnvironmentPreset();
        }
        EndPanel();
        if (!IsVisible())
        {
            Stop();
        }
    }

    void CinematicSequencerPanel::RenderFiles()
    {
        ImGui::SetNextItemWidth(Ui::Px(154));
        ImGui::InputText("##Take", m_take, sizeof(m_take));
        ImGui::SameLine();
        ImGui::TextDisabled(".sparkseq%s", IsModified() ? " *" : "");
        ImGui::SameLine();
        if (ImGui::Button("Save new"))
        {
            if (CinematicFiles::SaveNew(m_projectRoot, m_take, m_timeline, m_status))
            {
                SetModified(false);
                m_status = std::string("Saved ") + m_take + ".sparkseq in the project folder.";
            }
        }
        ImGui::SameLine();
        bool open = ImGui::Button("Open");
        ImGui::SameLine();
        bool clear = ImGui::Button("New");
        if ((open || clear) && IsModified())
        {
            m_openPending = open;
            open = clear = false;
            ImGui::OpenPopup("Discard unsaved timeline?");
        }
        if (ImGui::BeginPopupModal("Discard unsaved timeline?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            if (ImGui::Button("Cancel"))
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Discard changes"))
            {
                open = m_openPending;
                clear = !open;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (clear)
        {
            ResetTake();
        }
        if (open && CinematicFiles::Load(m_projectRoot, m_take, m_timeline, m_status))
        {
            Stop();
            m_selectedKey = -1;
            SelectCue(-1);
            SetModified(false);
            m_status = std::string("Opened ") + m_take + ".sparkseq";
        }
        if (!m_status.empty())
        {
            ImGui::TextWrapped("%s", m_status.c_str());
        }
        else if (m_projectRoot.empty())
        {
            ImGui::TextDisabled("Open a project to save takes and add WAV files.");
        }
        else
        {
            ImGui::TextDisabled("Type a take name to open it. Save revisions under a new name.");
        }
    }

    void CinematicSequencerPanel::RenderEnvironmentPreset()
    {
        if (!ImGui::CollapsingHeader("Environment preset"))
        {
            return;
        }

        ImGui::PushID("Environment");
        ImGui::TextWrapped(
            "Use --preset FILE in Verdant or other compatible players. Presets are separate from takes.");
        const auto before = m_environment;
        bool automatic = m_environment.weather == -1;
        if (ImGui::Checkbox("Follow shot weather", &automatic))
        {
            m_environment.weather = automatic ? -1.0f : 0.0f;
        }
        if (!automatic)
        {
            ImGui::SliderFloat("Storm", &m_environment.weather, 0, 1, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::SliderFloat("Wind", &m_environment.wind, 0, 2, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        int gi = static_cast<int>(m_environment.gi);
        if (ImGui::Combo("Indirect lighting", &gi, "Off\0One bounce\0Two bounces\0"))
        {
            m_environment.gi = static_cast<unsigned>(gi);
        }
        ImGui::BeginDisabled(gi == 0);
        ImGui::SliderFloat("GI intensity", &m_environment.intensity, 0, 2, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        ImGui::Checkbox("Clusters", &m_environment.clusters);
        ImGui::SameLine();
        ImGui::Checkbox("Camera tour", &m_environment.tour);
        ImGui::Checkbox("Reflections", &m_environment.reflections);
        ImGui::SameLine();
        ImGui::Checkbox("Puddles", &m_environment.puddles);

        if (ImGui::InputText("Project file", m_environmentPath, sizeof(m_environmentPath)) || m_environment != before)
        {
            m_environmentStatus.clear();
        }
        ImGui::BeginDisabled(m_projectRoot.empty());
        const bool load = ImGui::Button("Import");
        ImGui::SameLine();
        const bool save = ImGui::Button("Save or replace");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Reset"))
        {
            m_environment = {};
            m_environmentStatus.clear();
        }
        if (load || save)
        {
            const auto path = CinematicFiles::ConfinedPath(m_projectRoot, m_environmentPath);
            if (path.extension() != ".sparkenv")
            {
                m_environmentStatus = "Enter a project-relative .sparkenv path using forward slashes.";
            }
            else if (save)
            {
                m_environmentStatus = m_environment.Save(path) ? "Saved environment preset." : "Cannot save preset.";
            }
            else
            {
                m_environmentStatus = m_environment.Load(path) ? "Imported environment preset."
                                                               : "Cannot read a valid version 1 environment preset.";
            }
        }
        if (m_projectRoot.empty())
        {
            ImGui::TextDisabled("Open a project to import or save a preset.");
        }
        else if (!m_environmentStatus.empty())
        {
            ImGui::TextWrapped("%s", m_environmentStatus.c_str());
        }
        ImGui::PopID();
    }

    void CinematicSequencerPanel::RenderTempestPreset()
    {
        if (!ImGui::CollapsingHeader("Tempest preset"))
        {
            return;
        }

        ImGui::TextDisabled("Separate .preset file for Tempest playback and capture.");
        auto slider = [](const char* name, float& value, float low, float high)
        {
            float edit = value;
            if (ImGui::SliderFloat(name, &edit, low, high, "%.3f", ImGuiSliderFlags_AlwaysClamp) && edit >= low &&
                edit <= high)
            {
                value = edit;
            }
        };
        slider("Sea state", m_tempest.sea, 0, 1.25f);
        slider("Wind", m_tempest.wind, 0, 1.25f);
        slider("Buoyancy", m_tempest.buoyancy, .8f, 1.2f);
#ifndef _WIN32
        ImGui::InputText("Project preset", m_presetPath, sizeof(m_presetPath));
        ImGui::TextDisabled("Export under a new name in the project folder.");
#endif
        if (ImGui::Button("Import preset"))
        {
            TransferTempestPreset(false);
        }
        ImGui::SameLine();
        if (ImGui::Button("Export preset"))
        {
            TransferTempestPreset(true);
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset preset"))
        {
            m_tempest = {};
        }
    }

    void CinematicSequencerPanel::TransferTempestPreset(bool save)
    {
#ifdef _WIN32
        std::wstring buffer = L"Tempest.preset";
        buffer.resize(32768);
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = GetActiveWindow();
        dialog.lpstrFile = buffer.data();
        dialog.nMaxFile = static_cast<DWORD>(buffer.size());
        dialog.lpstrFilter = L"Tempest presets (*.preset)\0*.preset\0";
        dialog.lpstrDefExt = L"preset";
        dialog.lpstrInitialDir = m_projectRoot.empty() ? nullptr : m_projectRoot.c_str();
        dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
        if (!(save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog)))
        {
            if (CommDlgExtendedError())
                m_status = "Cannot open the preset file dialog.";
            return;
        }
        const std::filesystem::path path(buffer.c_str());
#else
        const auto path = CinematicFiles::ConfinedPath(m_projectRoot, m_presetPath);
#endif
        if (path.extension() != ".preset")
        {
            m_status = "Choose a .preset file.";
            return;
        }
        std::error_code ec;
        if (save)
        {
            std::ostringstream output;
            output.imbue(std::locale::classic());
            output << std::setprecision(std::numeric_limits<float>::max_digits10) << m_tempest.sea << ' '
                   << m_tempest.wind << ' ' << m_tempest.buoyancy << '\n';
#ifdef _WIN32
            const bool saved = output && CinematicFiles::Safety::PublishFileAtomically(path, output.str(), ec);
#else
            const bool saved = output && CinematicFiles::PublishNew(path, output.str());
#endif
            m_status = saved ? "Exported Tempest preset." : "Cannot write the Tempest preset.";
            return;
        }

        // Validate the full file before changing any slider.
        if (!std::filesystem::is_regular_file(path, ec) || std::filesystem::file_size(path, ec) > 4096 || ec)
        {
            m_status = "Cannot read preset. Choose a regular file of at most 4 KiB.";
            return;
        }
        std::ifstream input(path, std::ios::binary);
        input.imbue(std::locale::classic());
        TempestPreset next;
        auto separator = [&] { return std::isspace(static_cast<char>(input.peek()), std::locale::classic()); };
        if (!(input >> next.sea) || !separator() || !(input >> next.wind) || !separator() ||
            !(input >> next.buoyancy) ||
            !(next.sea >= 0 && next.sea <= 1.25f && next.wind >= 0 && next.wind <= 1.25f && next.buoyancy >= .8f &&
              next.buoyancy <= 1.2f) ||
            !(input >> std::ws).eof() || input.bad())
        {
            m_status = "Expected only sea state, wind (both 0 to 1.25) and buoyancy (0.8 to 1.2).";
            return;
        }
        m_tempest = next;
        m_status = "Imported Tempest preset.";
    }

    void CinematicSequencerPanel::RenderTransport()
    {
        ImGui::BeginDisabled(m_timeline.keys.empty() && m_timeline.cues.empty());
        if (ImGui::Button(m_playing ? "Pause" : m_paused ? "Resume" : "Play"))
        {
            TogglePlay();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Stop"))
        {
            Stop();
        }
        ImGui::SameLine();
        ImGui::Checkbox("Loop", &m_loop);
        ImGui::SameLine();
        float duration = m_timeline.duration;
        ImGui::SetNextItemWidth(Ui::Px(84));
        if (ImGui::DragFloat("Length", &duration, 0.1f, 0.1f, 600, "%.2f s", ImGuiSliderFlags_AlwaysClamp) &&
            std::isfinite(duration))
        {
            if ((!m_timeline.keys.empty() && duration < m_timeline.keys.back().time) ||
                (!m_timeline.cues.empty() && duration <= m_timeline.cues.back().time))
            {
                m_status = "Move or remove later keys and cues before shortening this take.";
            }
            else
            {
                m_timeline.duration = duration;
                Scrub(m_time);
                SetModified(true);
            }
        }
        ImGui::SameLine();
        float fps = m_timeline.fps;
        ImGui::SetNextItemWidth(Ui::Px(66));
        if (ImGui::DragFloat("fps", &fps, 1, 1, 240, "%.2f", ImGuiSliderFlags_AlwaysClamp) && std::isfinite(fps))
        {
            m_timeline.fps = fps;
            SetModified(true);
        }
        if (ImGui::Button("< Frame"))
        {
            Scrub((std::round(m_time * m_timeline.fps) - 1) / m_timeline.fps);
        }
        ImGui::SameLine();
        if (ImGui::Button("Frame >"))
        {
            Scrub((std::round(m_time * m_timeline.fps) + 1) / m_timeline.fps);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        float time = m_time;
        if (ImGui::SliderFloat("##Seconds", &time, 0, m_timeline.duration, "%.3f s", ImGuiSliderFlags_AlwaysClamp))
        {
            Scrub(time);
        }
    }

    void CinematicSequencerPanel::RenderTimeline()
    {
        const auto start = ImGui::GetCursorScreenPos();
        const float row = ImGui::GetFrameHeight();
        const float width = std::max(ImGui::GetContentRegionAvail().x, Ui::Px(80));
        const float pad = Ui::Px(8);
        const float scale = (width - 2 * pad) / m_timeline.duration;
        auto x = [&](float time) { return start.x + pad + time * scale; };
        auto* draw = ImGui::GetWindowDrawList();
        const float bottom = start.y + row * 2;
        draw->AddRectFilled(start, {start.x + width, bottom}, Ui::Col(Ui::Role::SurfaceRaised));
        draw->AddLine({start.x, start.y + row}, {start.x + width, start.y + row}, Ui::Col(Ui::Role::BorderSubtle));

        ImGui::InvisibleButton("##Timeline", {width, 2 * row});
        const auto mouse = ImGui::GetMousePos();
        if (ImGui::IsItemClicked() || (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)))
        {
            Scrub((mouse.x - start.x - pad) / scale);
        }

        auto markers = [&](const auto& track, bool camera, int selected)
        {
            const float y = start.y + row * (camera ? 0.5f : 1.5f);
            for (int i = 0; i < static_cast<int>(track.size()); ++i)
            {
                const float pos = x(track[i].time);
                const float r = Ui::Px(i == selected ? 7 : 5);
                const auto color = Ui::Col(i == selected ? Ui::Role::TextPrimary : Ui::Role::Secondary);
                if (camera)
                {
                    draw->AddQuadFilled({pos, y - r}, {pos + r, y}, {pos, y + r}, {pos - r, y}, color);
                }
                else
                {
                    draw->AddCircleFilled({pos, y}, r, color);
                }
                if (ImGui::IsItemHovered() && std::abs(mouse.x - pos) <= r && std::abs(mouse.y - y) <= row / 2)
                {
                    ImGui::SetTooltip("%s  %.3f s", camera ? "Camera" : m_timeline.cues[i].name.c_str(), track[i].time);
                    if (ImGui::IsItemClicked())
                    {
                        if (camera)
                        {
                            m_selectedKey = i;
                        }
                        else
                        {
                            SelectCue(i);
                        }
                        Scrub(track[i].time);
                    }
                }
            }
        };
        markers(m_timeline.keys, true, m_selectedKey);
        markers(m_timeline.cues, false, m_selectedCue);
        draw->AddLine({x(m_time), start.y}, {x(m_time), bottom}, Ui::Col(Ui::Role::AccentFill), Ui::Px(2));
    }

    void CinematicSequencerPanel::RenderCamera()
    {
        auto& keys = m_timeline.keys;
        ImGui::Text("Camera    %d keys", static_cast<int>(keys.size()));
        ImGui::SameLine();
        if (ImGui::Button("Key Game View"))
        {
            const auto pose = m_capture ? m_capture() : std::nullopt;
            if (!pose || !pose->IsValid())
            {
                m_status = "Open Game View with an active camera before capturing a key.";
            }
            else if (keys.size() >= CinematicFiles::MaxKeys)
            {
                m_status = "Camera track is full.";
            }
            else if (auto index = m_timeline.SetCameraKey(m_time, *pose))
            {
                m_selectedKey = static_cast<int>(*index);
                Scrub(m_time);
                SetModified(true);
                m_status = "Captured the Game View camera. Keying at the same time updates that pose.";
            }
        }
        if (m_previewing)
        {
            ImGui::SameLine();
            if (ImGui::Button("Release preview"))
            {
                const float time = m_time;
                Stop();
                m_time = time;
            }
        }

        if (keys.empty())
        {
            ImGui::TextDisabled("Capture a camera, move the playhead and key a second pose.");
            return;
        }
        char label[64] = "Choose a camera key";
        auto describe = [&](int index)
        {
            std::snprintf(label, sizeof(label), "Key %d   %.3f s%s", index + 1, keys[index].time,
                          keys[index].cut ? "  Cut" : "");
        };
        if (m_selectedKey >= 0)
        {
            describe(m_selectedKey);
        }
        ImGui::SetNextItemWidth(Ui::Px(165));
        if (ImGui::BeginCombo("##Key", label))
        {
            for (int i = 0; i < static_cast<int>(keys.size()); ++i)
            {
                describe(i);
                if (ImGui::Selectable(label, i == m_selectedKey))
                {
                    m_selectedKey = i;
                    Scrub(keys[i].time);
                }
            }
            ImGui::EndCombo();
        }
        if (m_selectedKey < 0)
        {
            return;
        }
        ImGui::SameLine();
        if (ImGui::Button("Move to playhead"))
        {
            const auto key = keys[m_selectedKey];
            if (std::any_of(keys.begin(), keys.end(), [&](const auto& k) { return k.time == m_time; }))
            {
                m_status = "There is already a key at the playhead.";
            }
            else if (const auto inserted = m_timeline.SetCameraKey(m_time, key.pose))
            {
                // Insert first so a rejected move leaves the original key and selection intact.
                const int destination = static_cast<int>(*inserted);
                const int original = m_selectedKey + (destination <= m_selectedKey ? 1 : 0);
                keys.erase(keys.begin() + original);
                m_selectedKey = destination - (original < destination ? 1 : 0);
                keys[m_selectedKey].cut = key.cut;
                Scrub(m_time);
                SetModified(true);
            }
            else
            {
                m_status = "Could not move the camera key to the playhead.";
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove key"))
        {
            keys.erase(keys.begin() + m_selectedKey);
            m_selectedKey = -1;
            Scrub(m_time);
            SetModified(true);
            return;
        }

        auto& key = keys[m_selectedKey];
        auto& p = key.pose;
        float xyz[] = {p.x, p.y, p.z};
        constexpr float degrees = 180 / std::numbers::pi_v<float>;
        float angles[] = {p.yaw * degrees, p.pitch * degrees};
        float fov = p.fov;
        bool changed = ImGui::DragFloat3("Position", xyz, 0.05f);
        changed |= ImGui::DragFloat2("Yaw / pitch (deg)", angles, 0.2f);
        ImGui::SetNextItemWidth(Ui::Px(126));
        changed |= ImGui::SliderFloat("FOV", &fov, 10, 160, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        ImGui::BeginDisabled(m_selectedKey == 0);
        changed |= ImGui::Checkbox("Cut to this key", &key.cut);
        ImGui::EndDisabled();
        if (changed)
        {
            const CinematicCameraPose pose{xyz[0], xyz[1], xyz[2], angles[0] / degrees, angles[1] / degrees, fov};
            if (pose.IsValid())
            {
                p = pose;
                Scrub(key.time);
                SetModified(true);
            }
        }
    }

    void CinematicSequencerPanel::SelectCue(int index)
    {
        m_selectedCue = index;
        if (index < 0)
        {
            m_cueName[0] = m_cuePath[0] = '\0';
            return;
        }
        const auto& cue = m_timeline.cues[index];
        std::snprintf(m_cueName, sizeof(m_cueName), "%s", cue.name.c_str());
        std::snprintf(m_cuePath, sizeof(m_cuePath), "%s", cue.path.c_str());
    }

    void CinematicSequencerPanel::RenderAudio()
    {
        auto& cues = m_timeline.cues;
        ImGui::Text("WAV    %d cues", static_cast<int>(cues.size()));
        ImGui::SameLine();
        if (ImGui::BeginCombo("##Cues", m_selectedCue < 0 ? "New cue" : cues[m_selectedCue].name.c_str()))
        {
            if (ImGui::Selectable("New cue", m_selectedCue < 0))
            {
                SelectCue(-1);
            }
            for (int i = 0; i < static_cast<int>(cues.size()); ++i)
            {
                char label[144];
                std::snprintf(label, sizeof(label), "%d   %.3f s   %s", i + 1, cues[i].time, cues[i].name.c_str());
                ImGui::PushID(i);
                if (ImGui::Selectable(label, m_selectedCue == i))
                {
                    SelectCue(i);
                    Scrub(cues[i].time);
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::InputText("Cue name", m_cueName, sizeof(m_cueName));
        ImGui::InputTextWithHint("Project WAV", "Assets/Audio/impact.wav", m_cuePath, sizeof(m_cuePath));
        const bool add = ImGui::Button("Add at playhead");
        bool edit = false;
        if (m_selectedCue >= 0)
        {
            ImGui::SameLine();
            edit = ImGui::Button("Update here");
        }
        if (add || edit)
        {
            if (add && cues.size() >= CinematicFiles::MaxCues)
            {
                m_status = "Audio track is full.";
            }
            else if (m_time >= m_timeline.duration)
            {
                m_status = "Place the cue before the end of the take.";
            }
            else if (!CinematicFiles::ValidText(m_cueName, sizeof(m_cueName) - 1) ||
                     !CinematicFiles::ResolveWave(m_projectRoot, m_cuePath))
            {
                m_status = "Enter a cue name and an existing project-relative WAV path using forward slashes.";
            }
            else
            {
                if (edit)
                {
                    cues.erase(cues.begin() + m_selectedCue);
                }
                const auto where = std::upper_bound(cues.begin(), cues.end(), m_time,
                                                    [](float t, const auto& cue) { return t < cue.time; });
                const auto added = cues.insert(where, CinematicAudioCue{m_time, m_cueName, m_cuePath});
                m_selectedCue = static_cast<int>(added - cues.begin());
                Scrub(m_time);
                SetModified(true);
                m_status = "Playback starts cues at or after the playhead.";
            }
        }
        if (m_selectedCue >= 0)
        {
            ImGui::SameLine();
            if (ImGui::Button("Remove cue"))
            {
                cues.erase(cues.begin() + m_selectedCue);
                SelectCue(-1);
                Scrub(m_time);
                SetModified(true);
            }
        }
#ifdef _WIN32
        ImGui::SameLine();
        if (ImGui::Button("Audition"))
        {
            Scrub(m_time);
            PlayCue({m_time, m_cueName, m_cuePath});
        }
#else
        ImGui::TextDisabled("WAV preview requires Windows. Cue times are saved on all platforms.");
#endif
    }
} // namespace SparkEditor
