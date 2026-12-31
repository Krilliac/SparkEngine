/**
 * @file PerformanceProfiler.cpp
 * @brief Implementation of the Performance Profiler panel
 * @author Spark Engine Team
 * @date 2025
 */

#include "../Profiler/PerformanceProfiler.h"
#include "ProfilerSampleMath.h"
#include "../Core/EditorIcons.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#include "Utils/LogMacros.h"
#include "Utils/Validate.h"
#include <imgui.h>
#include <iostream>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <fstream>

#ifdef SPARK_PLATFORM_WINDOWS
#if __has_include(<DXProgrammableCapture.h>)
#include <DXProgrammableCapture.h>
#define SPARK_EDITOR_HAS_DX_PROGRAMMABLE_CAPTURE 1
#else
#define SPARK_EDITOR_HAS_DX_PROGRAMMABLE_CAPTURE 0
#endif
#endif

using namespace DirectX;
namespace SparkEditor
{

    // Global profiler instance
    PerformanceProfiler* g_profiler = nullptr;

    // ============================================================================
    // PerformanceCounter Implementation
    // ============================================================================

    void PerformanceCounter::AddSample(float value)
    {
        if (!std::isfinite(value))
        {
            return;
        }
        currentValue = value;
        if (value < minValue)
        {
            minValue = value;
        }
        if (value > maxValue)
        {
            maxValue = value;
        }

        AppendProfilerSample(history, historySize, value);

        // Recalculate average
        double sum = 0.0;
        for (float v : history)
        {
            sum += v;
        }
        averageValue = history.empty() ? 0.0f : static_cast<float>(sum / static_cast<double>(history.size()));

        lastUpdate = std::chrono::steady_clock::now();
    }

    void PerformanceCounter::Clear()
    {
        currentValue = 0.0f;
        minValue = FLT_MAX;
        maxValue = -FLT_MAX;
        averageValue = 0.0f;
        history.clear();
    }

    float PerformanceCounter::GetSmoothedValue(float smoothingFactor) const
    {
        if (history.size() < 2)
        {
            return currentValue;
        }
        smoothingFactor = std::isfinite(smoothingFactor) ? std::clamp(smoothingFactor, 0.0f, 1.0f) : 0.1f;
        double smoothed = history[0];
        for (size_t i = 1; i < history.size(); ++i)
        {
            smoothed = smoothingFactor * static_cast<double>(history[i]) + (1.0 - smoothingFactor) * smoothed;
        }
        return static_cast<float>(smoothed);
    }

    // ============================================================================
    // CPUProfileSample Implementation
    // ============================================================================

    float CPUProfileSample::GetSelfTime() const
    {
        float childTime = 0.0f;
        for (const auto& child : children)
        {
            childTime += child->GetTotalTime();
        }
        return duration - childTime;
    }

    float CPUProfileSample::GetTotalTime() const
    {
        return duration;
    }

    // ============================================================================
    // PerformanceProfiler Implementation
    // ============================================================================

    PerformanceProfiler::PerformanceProfiler() : EditorPanel("Performance Profiler", "performance_profiler_panel") {}

    PerformanceProfiler::~PerformanceProfiler() {}

    bool PerformanceProfiler::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Performance Profiler panel");
        m_isProfiling = true;
        m_pendingGPUQueries.clear();
        m_gpuScopeStack.clear();
        m_currentGPUScopeDepth = 0;
        m_timestampSupported = false;
        m_pipelineStatsSupported = false;
        m_gpuBackendName = "Unsupported";
        m_gpuSupportStatus = "GPU backend not configured.";
        RefreshCaptureAvailability();
        return true;
    }

    void PerformanceProfiler::SyncPlayPacing(const std::filesystem::path& session)
    {
        namespace fs = std::filesystem;
        if (m_gameSession != session)
        {
            m_gameSession = session;
            m_gameSample = {};
            m_gameWatchError.clear();
            m_gameWatching = false;
        }
        if (session.empty() || Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(session))
            return;
        std::error_code ec;
        const auto control = session / "Pacing.enabled";
        const bool requested = IsVisible() && IsProfiling();
        if (m_gameWatching != requested)
        {
            if (requested)
            {
                if (!Spark::SaveFileDurability::PublishFileAtomically(control, "1", ec))
                {
                    m_gameWatchError = "Could not start sampling. " + ec.message();
                    return;
                }
            }
            else
            {
                fs::remove(control, ec);
                if (ec)
                {
                    m_gameWatchError = "Could not stop sampling. " + ec.message();
                    return;
                }
            }
            m_gameWatchError.clear();
            m_gameWatching = requested;
            m_gameSample.count = 0;
        }
        const auto report = session / "Pacing.status";
        if (!requested || !fs::is_regular_file(report, ec) || fs::file_size(report, ec) > 512 ||
            Spark::SaveFileDurability::PathContainsLinkOrReparseEscape(report))
            return;
        std::ifstream stream(report);
        Spark::Templates::PlayPacingSample next;
        if (next.Read(stream) && next.sequence > m_gameSample.sequence)
        {
            m_gameSample = next;
            m_gameSampleTime = std::chrono::steady_clock::now();
        }
    }

    void PerformanceProfiler::Update(float deltaTime)
    {
        if (!m_isProfiling)
            return;

        UpdateFrameData(deltaTime);

        m_currentFrameNumber++;
    }

    void PerformanceProfiler::Render()
    {
        if (!IsVisible())
            return;

        if (BeginPanel())
        {
            // Toolbar
            if (Spark::Ui::BeginPanelToolbar("ProfilerToolbar"))
            {
                if (m_isProfiling)
                {
                    if (Spark::Ui::SecondaryButton(ICON_FA_STOP " Stop Profiling"))
                    {
                        StopProfiling();
                    }
                }
                else
                {
                    if (Spark::Ui::PrimaryButton(ICON_FA_PLAY " Start Profiling"))
                    {
                        StartProfiling();
                    }
                }

                ImGui::SameLine();
                if (Spark::Ui::SecondaryButton(ICON_FA_TRASH " Clear Data"))
                {
                    ClearProfilingData();
                }
                Spark::Ui::EndPanelToolbar();
            }

            // Tab bar for different views
            if (ImGui::BeginTabBar("ProfilerTabs"))
            {
                if (ImGui::BeginTabItem("F5 game"))
                {
                    ImGui::TextWrapped("Time between game updates, including frame limiting and display waits. "
                                       "The other tabs measure the editor.");
                    if (!m_gameWatchError.empty())
                        ImGui::TextWrapped("%s", m_gameWatchError.c_str());
                    else if (m_gameSession.empty())
                        Spark::Ui::SecondaryText("Press F5 to start a game from this project.");
                    else if (!m_gameWatching)
                        Spark::Ui::SecondaryText("Start profiling to collect game frame times.");
                    else if (!m_gameSample.count)
                        Spark::Ui::SecondaryText("Waiting for game updates.");
                    else if (std::chrono::steady_clock::now() - m_gameSampleTime > std::chrono::seconds(3))
                        Spark::Ui::SecondaryText("No recent game updates. Check whether the game is paused.");
                    else
                    {
                        const char* labels[] = {"30 FPS", "60 FPS", "90 FPS", "120 FPS", "144 FPS"};
                        constexpr unsigned targets[] = {30, 60, 90, 120, 144};
                        ImGui::SetNextItemWidth(Spark::Ui::Em(8));
                        ImGui::Combo("Target", &m_frameTarget, labels, IM_ARRAYSIZE(labels));
                        const auto target = targets[m_frameTarget];
                        Spark::Ui::KeyValue("Budget", "%.2f ms", 1000.0 / target);
                        Spark::Ui::KeyValue("Average", "%.1f updates/s over %u samples",
                                            1000.0 / m_gameSample.average, m_gameSample.count);
                        Spark::Ui::KeyValue("Median", "%.2f ms", m_gameSample.median);
                        Spark::Ui::KeyValue("95th percentile", "%.2f ms", m_gameSample.p95);
                        Spark::Ui::KeyValue("99th percentile", "%.2f ms", m_gameSample.p99);
                        Spark::Ui::KeyValue("Longest", "%.2f ms", m_gameSample.longest);
                        ImGui::TextWrapped("%s", m_gameSample.Recommendation(target));
                    }
                    ImGui::EndTabItem();
                }
                if (m_showOverview && ImGui::BeginTabItem("Overview"))
                {
                    RenderOverviewPanel();
                    ImGui::EndTabItem();
                }
                if (m_showCPUProfiler && ImGui::BeginTabItem("CPU"))
                {
                    RenderCPUProfilerPanel();
                    ImGui::EndTabItem();
                }
                if (m_showGPUProfiler && ImGui::BeginTabItem("GPU"))
                {
                    RenderGPUProfilerPanel();
                    ImGui::EndTabItem();
                }
                if (m_showMemoryProfiler && ImGui::BeginTabItem("Memory"))
                {
                    RenderMemoryProfilerPanel();
                    ImGui::EndTabItem();
                }
                if (m_showCounters && ImGui::BeginTabItem("Counters"))
                {
                    RenderPerformanceCountersPanel();
                    ImGui::EndTabItem();
                }
                if (m_showOptimization && ImGui::BeginTabItem("Optimization"))
                {
                    RenderOptimizationPanel();
                    ImGui::EndTabItem();
                }
                if (m_showConfiguration && ImGui::BeginTabItem("Configuration"))
                {
                    RenderConfigurationPanel();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        EndPanel();
    }

    void PerformanceProfiler::Shutdown()
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Shutting down Performance Profiler panel");
        StopProfiling();
    }

    bool PerformanceProfiler::HandleEvent(const std::string& /*eventType*/, void* /*eventData*/)
    {
        return false;
    }

    void PerformanceProfiler::StartProfiling()
    {
        m_isProfiling = true;
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Started profiling session");
    }

    void PerformanceProfiler::StopProfiling()
    {
        m_isProfiling = false;
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Stopped profiling session");
    }

    uint32_t PerformanceProfiler::BeginCPUSample(const std::string& name, const std::string& category)
    {
        if (!m_isProfiling)
            return 0;

        std::lock_guard<std::mutex> lock(m_cpuSampleMutex);

        auto sample = std::make_unique<CPUProfileSample>();
        sample->name = name;
        sample->category = category;
        sample->startTime = std::chrono::high_resolution_clock::now();

        uint32_t id = m_nextCPUSampleID++;
        m_cpuSampleMap[id] = sample.get();
        m_activeCPUSamples.push_back(std::move(sample));

        return id;
    }

    void PerformanceProfiler::EndCPUSample(uint32_t sampleID)
    {
        if (!m_isProfiling)
            return;

        std::lock_guard<std::mutex> lock(m_cpuSampleMutex);

        auto it = m_cpuSampleMap.find(sampleID);
        if (it != m_cpuSampleMap.end())
        {
            auto* sample = it->second;
            sample->endTime = std::chrono::high_resolution_clock::now();
            sample->duration = std::chrono::duration<float, std::milli>(sample->endTime - sample->startTime).count();
            m_cpuSampleMap.erase(it);
        }
    }

    void PerformanceProfiler::SetDevice(ID3D11Device* device, ID3D11DeviceContext* context)
    {
        m_device = device;
        m_context = context;

#ifdef SPARK_PLATFORM_WINDOWS
        m_timestampSupported = false;
        m_pipelineStatsSupported = false;
        m_gpuBackendName = "Unsupported";
        m_gpuSupportStatus = "GPU profiling unavailable (D3D11 device/context missing).";

        if (!m_device || !m_context)
        {
            return;
        }

        m_gpuBackendName = "D3D11";
        m_gpuSupportStatus = "D3D11 GPU profiling ready.";

        D3D11_QUERY_DESC timestampDesc = {};
        timestampDesc.Query = D3D11_QUERY_TIMESTAMP;
        Microsoft::WRL::ComPtr<ID3D11Query> testTimestampQuery;
        if (SUCCEEDED(m_device->CreateQuery(&timestampDesc, testTimestampQuery.ReleaseAndGetAddressOf())))
        {
            m_timestampSupported = true;
        }
        else
        {
            m_gpuSupportStatus = "D3D11 backend active, but timestamp queries are unsupported.";
        }

        D3D11_QUERY_DESC pipelineDesc = {};
        pipelineDesc.Query = D3D11_QUERY_PIPELINE_STATISTICS;
        Microsoft::WRL::ComPtr<ID3D11Query> testPipelineQuery;
        if (SUCCEEDED(m_device->CreateQuery(&pipelineDesc, testPipelineQuery.ReleaseAndGetAddressOf())))
        {
            m_pipelineStatsSupported = true;
        }

        if (m_timestampSupported && !m_pipelineStatsSupported)
        {
            m_gpuSupportStatus = "D3D11 timestamps enabled; pipeline statistics unavailable.";
        }
#endif // SPARK_PLATFORM_WINDOWS
    }

    void PerformanceProfiler::BeginGPUSample(const std::string& name, const std::string& shaderName)
    {
        if (!m_isProfiling)
            return;

        GPUProfileSample sample;
        sample.name = name;
        sample.shaderName = shaderName;
        sample.depth = m_currentGPUScopeDepth;
        m_activeGPUSamples[name] = sample;
        m_gpuScopeStack.push_back(name);
        m_currentGPUScopeDepth++;

#ifdef SPARK_PLATFORM_WINDOWS
        // Issue a D3D11 timestamp query if device is available
        if (m_device && m_context && m_timestampSupported)
        {
            // Start the per-frame disjoint query if not already active
            if (!m_disjointActive)
            {
                D3D11_QUERY_DESC disjointDesc = {};
                disjointDesc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
                HRESULT hr = m_device->CreateQuery(&disjointDesc, m_disjointQuery.ReleaseAndGetAddressOf());
                if (SUCCEEDED(hr))
                {
                    m_context->Begin(m_disjointQuery.Get());
                    m_disjointActive = true;
                }
            }

            if (m_pipelineStatsSupported && !m_pipelineStatsActive)
            {
                D3D11_QUERY_DESC pipelineDesc = {};
                pipelineDesc.Query = D3D11_QUERY_PIPELINE_STATISTICS;
                HRESULT pipelineHr =
                    m_device->CreateQuery(&pipelineDesc, m_pipelineStatsQuery.ReleaseAndGetAddressOf());
                if (SUCCEEDED(pipelineHr))
                {
                    m_context->Begin(m_pipelineStatsQuery.Get());
                    m_pipelineStatsActive = true;
                }
            }

            GPUQueryPair queryPair;
            queryPair.name = name;
            queryPair.shaderName = shaderName;
            queryPair.depth = sample.depth;

            D3D11_QUERY_DESC tsDesc = {};
            tsDesc.Query = D3D11_QUERY_TIMESTAMP;

            HRESULT hr = m_device->CreateQuery(&tsDesc, queryPair.beginQuery.GetAddressOf());
            if (SUCCEEDED(hr))
            {
                hr = m_device->CreateQuery(&tsDesc, queryPair.endQuery.GetAddressOf());
            }

            if (SUCCEEDED(hr))
            {
                m_context->End(queryPair.beginQuery.Get()); // Timestamp queries use End(), not Begin()
                queryPair.begun = true;
                m_pendingGPUQueries.push_back(std::move(queryPair));
            }
        }
#endif // SPARK_PLATFORM_WINDOWS
    }

    void PerformanceProfiler::EndGPUSample(const std::string& name)
    {
        if (!m_isProfiling)
            return;

#ifdef SPARK_PLATFORM_WINDOWS
        // Issue the end timestamp query
        if (m_context)
        {
            for (auto it = m_pendingGPUQueries.rbegin(); it != m_pendingGPUQueries.rend(); ++it)
            {
                if (it->name == name && it->begun && !it->ended)
                {
                    m_context->End(it->endQuery.Get());
                    it->ended = true;
                    break;
                }
            }
        }
#endif // SPARK_PLATFORM_WINDOWS

        m_activeGPUSamples.erase(name);

        if (!m_gpuScopeStack.empty())
        {
            m_gpuScopeStack.pop_back();
        }
        if (m_currentGPUScopeDepth > 0)
        {
            m_currentGPUScopeDepth--;
        }
    }

    void PerformanceProfiler::RecordMemoryAllocation(const std::string& category, size_t bytes, void* pointer)
    {
        std::lock_guard<std::mutex> lock(m_memoryMutex);

        if (pointer)
        {
            m_memoryAllocations[pointer] = {category, bytes};
        }
        m_memoryCategories[category].allocatedBytes += bytes;
        m_memoryCategories[category].allocationCount++;
        m_memoryCategories[category].totalAllocatedBytes += bytes;
    }

    void PerformanceProfiler::RecordMemoryDeallocation(void* pointer)
    {
        std::lock_guard<std::mutex> lock(m_memoryMutex);

        auto it = m_memoryAllocations.find(pointer);
        if (it != m_memoryAllocations.end())
        {
            auto& [category, bytes] = it->second;
            m_memoryCategories[category].allocatedBytes -= bytes;
            m_memoryCategories[category].deallocationCount++;
            m_memoryAllocations.erase(it);
        }
    }

    uint32_t PerformanceProfiler::AddPerformanceCounter(const std::string& name, ProfilerSampleType type,
                                                        const std::string& unit)
    {
        PerformanceCounter counter;
        counter.name = name;
        counter.type = type;
        counter.unit = unit;
        counter.historySize = m_config.maxCounterHistory;
        m_performanceCounters.push_back(counter);
        return m_nextCounterID++;
    }

    void PerformanceProfiler::UpdatePerformanceCounter(uint32_t counterID, float value)
    {
        if (counterID > 0 && counterID <= m_performanceCounters.size())
        {
            m_performanceCounters[counterID - 1].AddSample(value);
        }
    }

    const FrameProfileData* PerformanceProfiler::GetCurrentFrame() const
    {
        return m_currentFrame.get();
    }

    const FrameProfileData* PerformanceProfiler::GetFrame(int frameIndex) const
    {
        if (frameIndex < 0 || frameIndex >= static_cast<int>(m_frameHistory.size()))
        {
            return nullptr;
        }
        return m_frameHistory[m_frameHistory.size() - 1 - frameIndex].get();
    }

    bool PerformanceProfiler::ApplyOptimization(int suggestionIndex)
    {
        if (suggestionIndex < 0 || suggestionIndex >= static_cast<int>(m_optimizationSuggestions.size()))
        {
            return false;
        }
        auto& suggestion = m_optimizationSuggestions[suggestionIndex];
        if (suggestion.isAutomatable && suggestion.automateFunction)
        {
            return suggestion.automateFunction();
        }
        return false;
    }

    bool PerformanceProfiler::ExportProfilingData(const std::string& filePath, const std::string& format)
    {
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Exporting profiling data to '%s' (format=%s)", filePath.c_str(),
                       format.c_str());
        try
        {
            std::ofstream file(filePath);
            if (!file.is_open())
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Failed to open file for profiling export: %s",
                                filePath.c_str());
                return false;
            }

            if (format == "json")
            {
                file << "{\n  \"profiling_data\": {\n";
                file << "    \"frame_count\": " << m_frameHistory.size() << ",\n";
                file << "    \"frames\": [\n";
                for (size_t i = 0; i < m_frameHistory.size(); ++i)
                {
                    const auto& frame = m_frameHistory[i];
                    file << "      {\n";
                    file << "        \"frameNumber\": " << frame->frameNumber << ",\n";
                    file << "        \"frameTime\": " << std::fixed << std::setprecision(3) << frame->frameTime
                         << ",\n";
                    file << "        \"fps\": " << frame->fps << ",\n";
                    file << "        \"cpuTime\": " << frame->cpuTime << ",\n";
                    file << "        \"gpuTime\": " << frame->gpuTime << ",\n";
                    file << "        \"drawCalls\": " << frame->drawCalls << ",\n";
                    file << "        \"triangles\": " << frame->triangles << ",\n";
                    file << "        \"systemMemoryUsage\": " << frame->systemMemoryUsage << ",\n";
                    file << "        \"videoMemoryUsage\": " << frame->videoMemoryUsage << "\n";
                    file << "      }" << (i + 1 < m_frameHistory.size() ? "," : "") << "\n";
                }
                file << "    ]\n  }\n}\n";
            }
            else if (format == "csv")
            {
                file << "frameNumber,frameTime,fps,cpuTime,gpuTime,drawCalls,triangles,systemMemory,videoMemory\n";
                for (const auto& frame : m_frameHistory)
                {
                    file << frame->frameNumber << "," << std::fixed << std::setprecision(3) << frame->frameTime << ","
                         << frame->fps << "," << frame->cpuTime << "," << frame->gpuTime << "," << frame->drawCalls
                         << "," << frame->triangles << "," << frame->systemMemoryUsage << "," << frame->videoMemoryUsage
                         << "\n";
                }
            }
            else
            {
                file << "Spark Engine Profiling Data Export\n";
                file << "================================\n";
                file << "Total Frames: " << m_frameHistory.size() << "\n\n";
                for (const auto& frame : m_frameHistory)
                {
                    file << "Frame: " << frame->frameNumber << "  Time: " << std::fixed << std::setprecision(2)
                         << frame->frameTime << "ms" << "  FPS: " << frame->fps << "  CPU: " << frame->cpuTime << "ms"
                         << "  GPU: " << frame->gpuTime << "ms" << "  Draw Calls: " << frame->drawCalls << "\n";
                }
            }

            file.close();
            std::cout << "Exported profiling data to: " << filePath << " (format: " << format << ")\n";
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    bool PerformanceProfiler::ImportProfilingData(const std::string& filePath)
    {
        try
        {
            std::ifstream file(filePath);
            if (!file.is_open())
                return false;

            ClearProfilingData();
            std::string line;
            std::unique_ptr<FrameProfileData> frame;

            while (std::getline(file, line))
            {
                // Detect frame boundaries
                if (line.find("\"frameNumber\"") != std::string::npos || line.find("Frame:") != std::string::npos)
                {
                    if (frame)
                    {
                        AppendProfilerSample(m_frameHistory, m_config.maxFrameHistory, std::move(frame));
                    }
                    frame = std::make_unique<FrameProfileData>();
                }
                if (!frame)
                {
                    continue;
                }

                // Parse key-value pairs from JSON or text format
                auto extractFloat = [&](const std::string& key) -> float
                {
                    auto pos = line.find(key);
                    if (pos == std::string::npos)
                        return -1.0f;
                    pos += key.length();
                    while (pos < line.size() && !std::isdigit(static_cast<unsigned char>(line[pos])) &&
                           line[pos] != '-')
                    {
                        ++pos;
                    }
                    if (pos >= line.size())
                        return -1.0f;
                    try
                    {
                        const float value = std::stof(line.substr(pos));
                        return std::isfinite(value) ? value : -1.0f;
                    }
                    catch (...)
                    {
                        return -1.0f;
                    }
                };

                float val;
                if ((val = extractFloat("frameTime")) >= 0)
                    frame->frameTime = val;
                if ((val = extractFloat("fps")) >= 0)
                    frame->fps = val;
                if ((val = extractFloat("cpuTime")) >= 0)
                    frame->cpuTime = val;
                if ((val = extractFloat("gpuTime")) >= 0)
                    frame->gpuTime = val;
                if ((val = extractFloat("drawCalls")) >= 0 &&
                    static_cast<double>(val) <= (std::numeric_limits<int>::max)())
                {
                    frame->drawCalls = static_cast<int>(val);
                }
                if ((val = extractFloat("triangles")) >= 0 &&
                    static_cast<double>(val) <= (std::numeric_limits<int>::max)())
                {
                    frame->triangles = static_cast<int>(val);
                }
            }

            if (frame)
            {
                AppendProfilerSample(m_frameHistory, m_config.maxFrameHistory, std::move(frame));
            }

            file.close();
            std::cout << "Imported profiling data from: " << filePath << " (" << m_frameHistory.size() << " frames)\n";
            return !m_frameHistory.empty();
        }
        catch (...)
        {
            return false;
        }
    }

    void PerformanceProfiler::ClearProfilingData()
    {
        m_frameHistory.clear();
        m_hasFrameSample = false;
        m_avgFrameTime = m_avgFps = m_minFrameTime = m_maxFrameTime = 0.0f;
        m_p50FrameTime = m_p95FrameTime = m_p99FrameTime = 0.0f;
        m_nextCounterID = 1;
        m_currentFrame.reset();
        m_activeCPUSamples.clear();
        m_cpuSampleMap.clear();
        m_activeGPUSamples.clear();
        m_performanceCounters.clear();
        m_detectedBottlenecks.clear();
        m_optimizationSuggestions.clear();
        m_snapshots.clear();
        std::cout << "Cleared all profiling data\n";
    }

    void PerformanceProfiler::SetConfiguration(const ProfilerConfig& config)
    {
        m_config = config;
        m_config.maxFrameHistory = std::max(1, config.maxFrameHistory);
        m_config.maxCounterHistory = std::max(1, config.maxCounterHistory);
        m_config.analysisWindowSize = std::max(1, config.analysisWindowSize);
        m_config.targetFrameRate =
            std::isfinite(config.targetFrameRate) && config.targetFrameRate > 0.0f ? config.targetFrameRate : 60.0f;
        for (auto& counter : m_performanceCounters)
        {
            counter.historySize = m_config.maxCounterHistory;
        }
    }

    uint32_t PerformanceProfiler::TakeSnapshot(const std::string& name)
    {
        PerformanceSnapshot snapshot;
        snapshot.name = name;
        snapshot.timestamp = std::chrono::steady_clock::now();
        if (m_currentFrame)
        {
            snapshot.frameData.frameNumber = m_currentFrame->frameNumber;
            snapshot.frameData.frameTime = m_currentFrame->frameTime;
            snapshot.frameData.fps = m_currentFrame->fps;
            snapshot.frameData.cpuTime = m_currentFrame->cpuTime;
            snapshot.frameData.gpuTime = m_currentFrame->gpuTime;
            snapshot.frameData.drawCalls = m_currentFrame->drawCalls;
        }
        snapshot.counters = m_performanceCounters;
        m_snapshots.push_back(std::move(snapshot));
        return m_nextSnapshotID++;
    }

    std::string PerformanceProfiler::CompareSnapshots(uint32_t snapshot1, uint32_t snapshot2)
    {
        if (snapshot1 == 0 || snapshot2 == 0 || snapshot1 > m_snapshots.size() || snapshot2 > m_snapshots.size())
        {
            return "Invalid snapshot IDs";
        }

        const auto& s1 = m_snapshots[snapshot1 - 1];
        const auto& s2 = m_snapshots[snapshot2 - 1];

        std::stringstream ss;
        ss << "Comparing: " << s1.name << " vs " << s2.name << "\n";
        ss << "Frame time: " << s1.frameData.frameTime << " vs " << s2.frameData.frameTime << " ms\n";
        return ss.str();
    }

    std::string PerformanceProfiler::GetTrendAnalysis(const std::string& metric, float timespan)
    {
        if (m_frameHistory.empty())
        {
            return "No profiling data available for trend analysis.";
        }

        // Collect metric values over the timespan
        std::vector<float> values;
        auto now = std::chrono::steady_clock::now();

        for (const auto& frame : m_frameHistory)
        {
            float age = std::chrono::duration<float>(now - frame->timestamp).count();
            if (age > timespan)
                continue;

            float val = 0.0f;
            if (metric == "frameTime")
                val = frame->frameTime;
            else if (metric == "fps")
                val = frame->fps;
            else if (metric == "cpuTime")
                val = frame->cpuTime;
            else if (metric == "gpuTime")
                val = frame->gpuTime;
            else if (metric == "drawCalls")
                val = static_cast<float>(frame->drawCalls);
            else if (metric == "triangles")
                val = static_cast<float>(frame->triangles);
            else
                val = frame->frameTime; // default to frame time

            values.push_back(val);
        }

        if (values.empty())
        {
            return "No data points found for metric '" + metric + "' in the specified timespan.";
        }

        // Calculate statistics
        float sum = 0.0f, minVal = FLT_MAX, maxVal = -FLT_MAX;
        for (float v : values)
        {
            sum += v;
            if (v < minVal)
                minVal = v;
            if (v > maxVal)
                maxVal = v;
        }
        float avg = sum / static_cast<float>(values.size());

        // Calculate standard deviation
        float varianceSum = 0.0f;
        for (float v : values)
        {
            float diff = v - avg;
            varianceSum += diff * diff;
        }
        float stddev = std::sqrt(varianceSum / static_cast<float>(values.size()));

        // Determine trend by comparing first half vs second half averages
        size_t mid = values.size() / 2;
        float firstHalfAvg = 0.0f, secondHalfAvg = 0.0f;
        for (size_t i = 0; i < mid; ++i)
            firstHalfAvg += values[i];
        for (size_t i = mid; i < values.size(); ++i)
            secondHalfAvg += values[i];
        if (mid > 0)
            firstHalfAvg /= static_cast<float>(mid);
        if (values.size() > mid)
            secondHalfAvg /= static_cast<float>(values.size() - mid);

        float changePercent = (firstHalfAvg != 0.0f) ? ((secondHalfAvg - firstHalfAvg) / firstHalfAvg) * 100.0f : 0.0f;

        std::string trend;
        if (changePercent > 5.0f)
            trend = "DEGRADING";
        else if (changePercent < -5.0f)
            trend = "IMPROVING";
        else
            trend = "STABLE";

        std::stringstream ss;
        ss << std::fixed << std::setprecision(2);
        ss << "Trend Analysis for '" << metric << "' (last " << timespan << "s):\n";
        ss << "  Samples: " << values.size() << "\n";
        ss << "  Average: " << avg << "\n";
        ss << "  Min: " << minVal << "  Max: " << maxVal << "\n";
        ss << "  Std Dev: " << stddev << "\n";
        ss << "  Trend: " << trend << " (" << std::showpos << changePercent << "%)\n";

        return ss.str();
    }

    // ============================================================================
    // Private Methods
    // ============================================================================

    void PerformanceProfiler::RenderOverviewPanel()
    {
        Spark::Ui::SubHeader("Performance Overview");

        if (m_currentFrame && m_hasFrameSample)
        {
            if (Spark::Ui::BeginPropertyGrid("ProfilerFrameStats"))
            {
                Spark::Ui::PropertyLabel("Frame");
                Spark::Ui::MonoText("%d", m_currentFrame->frameNumber);
                Spark::Ui::PropertyLabel("Frame Time");
                Spark::Ui::MonoText("%.2f ms", m_currentFrame->frameTime);
                Spark::Ui::PropertyLabel("FPS");
                Spark::Ui::MonoText("%.1f", m_currentFrame->fps);
                Spark::Ui::PropertyLabel("Average");
                Spark::Ui::MonoText("%.2f ms (%.1f FPS)", m_avgFrameTime, m_avgFps);
                Spark::Ui::PropertyLabel("Min/Max");
                Spark::Ui::MonoText("%.2f ms / %.2f ms", m_minFrameTime, m_maxFrameTime);
                Spark::Ui::PropertyLabel("p50/p95/p99");
                Spark::Ui::MonoText("%.2f / %.2f / %.2f ms", m_p50FrameTime, m_p95FrameTime, m_p99FrameTime);
                Spark::Ui::EndPropertyGrid();
            }

            Spark::Ui::SubHeader("Capture");
            if (Spark::Ui::BeginPropertyGrid("ProfilerCaptureStats"))
            {
                Spark::Ui::PropertyLabel("CPU/GPU");
                Spark::Ui::MonoText("%.2f ms / %.2f ms", m_currentFrame->cpuTime, m_currentFrame->gpuTime);
                Spark::Ui::PropertyLabel("Draw Calls");
                Spark::Ui::MonoText("%d", m_currentFrame->drawCalls);
                Spark::Ui::PropertyLabel("GPU Backend");
                ImGui::TextUnformatted(m_currentFrame->gpuProfilerBackend.c_str());
                Spark::Ui::EndPropertyGrid();
            }
            ImGui::PushTextWrapPos(0.0f);
            Spark::Ui::SecondaryText("CPU/GPU time and draw calls are only populated by an imported capture.");
            Spark::Ui::SecondaryText("%s", m_currentFrame->gpuProfilerStatus.c_str());
            ImGui::PopTextWrapPos();
        }
        else
        {
            Spark::Ui::EmptyState(ICON_FA_TACHOMETER_ALT, "No profiling data available",
                                  "The profiler has not received a frame with a non-zero delta yet.");
        }
    }

    void PerformanceProfiler::RenderCPUProfilerPanel()
    {
        Spark::Ui::SubHeader("CPU Profiler");

        if (m_currentFrame && !m_currentFrame->cpuSamples.empty())
        {
            for (const auto& sample : m_currentFrame->cpuSamples)
            {
                RenderCPUSampleHierarchy(sample.get(), 0);
            }
        }
        else
        {
            Spark::Ui::EmptyState(ICON_FA_CHART_BAR, "No CPU samples available");
        }
    }

    void PerformanceProfiler::RenderGPUProfilerPanel()
    {
        Spark::Ui::SubHeader("GPU Profiler");
        Spark::Ui::KeyValue("Backend:", "%s", m_gpuBackendName.c_str());
        ImGui::PushTextWrapPos(0.0f);
        Spark::Ui::SecondaryText("%s", m_gpuSupportStatus.c_str());
        ImGui::PopTextWrapPos();
        if (Spark::Ui::SecondaryButton(ICON_FA_CAMERA " Trigger GPU Capture"))
        {
            TriggerExternalGPUCapture();
        }
        ImGui::SameLine();
        if (Spark::Ui::SecondaryButton(ICON_FA_SYNC_ALT " Refresh Capture Support"))
        {
            RefreshCaptureAvailability();
        }
        ImGui::TextWrapped("%s", m_captureStatus.c_str());
        ImGui::Separator();

        if (m_currentFrame && !m_currentFrame->gpuSamples.empty())
        {
            if (Spark::Ui::BeginPropertyGrid("ProfilerGpuTimes"))
            {
                Spark::Ui::PropertyLabel("GPU Time");
                Spark::Ui::MonoText("%.2f ms", m_currentFrame->gpuTime);
                Spark::Ui::PropertyLabel("CPU Time");
                Spark::Ui::MonoText("%.2f ms", m_currentFrame->cpuTime);
                Spark::Ui::PropertyLabel("Frame Time");
                Spark::Ui::MonoText("%.2f ms", m_currentFrame->frameTime);
                Spark::Ui::EndPropertyGrid();
            }

            if (m_currentFrame->gpuPipelineStatsSupported)
            {
                Spark::Ui::SubHeader("Pipeline Statistics");
                if (Spark::Ui::BeginPropertyGrid("ProfilerPipelineStats"))
                {
                    Spark::Ui::PropertyLabel("IA Vertices");
                    Spark::Ui::MonoText("%llu", static_cast<unsigned long long>(m_currentFrame->pipelineIAVertices));
                    Spark::Ui::PropertyLabel("IA Primitives");
                    Spark::Ui::MonoText("%llu", static_cast<unsigned long long>(m_currentFrame->pipelineIAPrimitives));
                    Spark::Ui::PropertyLabel("VS Invocations");
                    Spark::Ui::MonoText("%llu", static_cast<unsigned long long>(m_currentFrame->pipelineVSInvocations));
                    Spark::Ui::PropertyLabel("PS Invocations");
                    Spark::Ui::MonoText("%llu", static_cast<unsigned long long>(m_currentFrame->pipelinePSInvocations));
                    Spark::Ui::PropertyLabel("CS Invocations");
                    Spark::Ui::MonoText("%llu", static_cast<unsigned long long>(m_currentFrame->pipelineCSInvocations));
                    Spark::Ui::EndPropertyGrid();
                }
            }

            Spark::Ui::SubHeader("GPU Timeline (per pass)");
            if (Spark::Ui::BeginDataTable("GpuTimeline", 3))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Pass");
                ImGui::TableSetupColumn("Time (ms)");
                ImGui::TableSetupColumn("Draw Calls");
                ImGui::TableHeadersRow();
                for (const auto& sample : m_currentFrame->gpuSamples)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    // Nested passes are indented by depth so the timeline still reads as a hierarchy.
                    const std::string label = std::string(sample.depth * 2, ' ') + sample.name;
                    ImGui::TextUnformatted(label.c_str());
                    ImGui::TableNextColumn();
                    Spark::Ui::TableNumber("%.2f", sample.duration);
                    ImGui::TableNextColumn();
                    Spark::Ui::TableNumber("%d", sample.drawCalls);
                }
                ImGui::EndTable();
            }
        }
        else
        {
            if (m_timestampSupported)
            {
                Spark::Ui::EmptyState(ICON_FA_CHART_BAR, "No GPU samples available");
            }
            else
            {
                Spark::Ui::UnavailableFeature("GPU timestamp timeline",
                                              "Timestamps are not supported on this backend/build.");
            }
        }
    }

    bool PerformanceProfiler::TriggerExternalGPUCapture()
    {
#ifndef NDEBUG
#ifdef SPARK_PLATFORM_WINDOWS
        if (m_renderDocCaptureAvailable)
        {
            HMODULE renderDocModule = GetModuleHandleA("renderdoc.dll");
            if (renderDocModule)
            {
                using TriggerCaptureFn = void (*)();
                auto triggerCapture =
                    reinterpret_cast<TriggerCaptureFn>(GetProcAddress(renderDocModule, "RENDERDOC_TriggerCapture"));
                if (triggerCapture)
                {
                    triggerCapture();
                    m_captureStatus = "Triggered RenderDoc capture.";
                    return true;
                }
            }
        }

        if (m_pixCaptureAvailable)
        {
#if SPARK_EDITOR_HAS_DX_PROGRAMMABLE_CAPTURE
            HMODULE dxgiDebug = LoadLibraryExW(L"dxgidebug.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (dxgiDebug)
            {
                auto getDebugInterface = reinterpret_cast<HRESULT(WINAPI*)(UINT, REFIID, void**)>(
                    GetProcAddress(dxgiDebug, "DXGIGetDebugInterface1"));
                if (getDebugInterface)
                {
                    Microsoft::WRL::ComPtr<IDXGraphicsAnalysis> graphicsAnalysis;
                    HRESULT hr = getDebugInterface(0, __uuidof(IDXGraphicsAnalysis),
                                                   reinterpret_cast<void**>(graphicsAnalysis.GetAddressOf()));
                    if (SUCCEEDED(hr) && graphicsAnalysis)
                    {
                        graphicsAnalysis->BeginCapture();
                        graphicsAnalysis->EndCapture();
                        graphicsAnalysis.Reset();
                        FreeLibrary(dxgiDebug);
                        m_captureStatus = "Triggered PIX capture.";
                        return true;
                    }
                    graphicsAnalysis.Reset();
                }
                FreeLibrary(dxgiDebug);
            }
#endif
        }

        m_captureStatus = "No capture API available (RenderDoc/PIX not attached).";
        return false;
#else
        m_captureStatus = "Capture trigger currently implemented for Windows D3D11 only.";
        return false;
#endif
#else
        m_captureStatus = "Capture trigger disabled in non-dev builds.";
        return false;
#endif
    }

    void PerformanceProfiler::RefreshCaptureAvailability()
    {
#ifndef NDEBUG
#ifdef SPARK_PLATFORM_WINDOWS
        HMODULE renderDocModule = GetModuleHandleA("renderdoc.dll");
        m_renderDocCaptureAvailable =
            renderDocModule != nullptr && GetProcAddress(renderDocModule, "RENDERDOC_TriggerCapture") != nullptr;

        m_pixCaptureAvailable = false;
#if SPARK_EDITOR_HAS_DX_PROGRAMMABLE_CAPTURE
        HMODULE dxgiDebug = LoadLibraryExW(L"dxgidebug.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dxgiDebug)
        {
            auto getDebugInterface = reinterpret_cast<HRESULT(WINAPI*)(UINT, REFIID, void**)>(
                GetProcAddress(dxgiDebug, "DXGIGetDebugInterface1"));
            if (getDebugInterface)
            {
                Microsoft::WRL::ComPtr<IDXGraphicsAnalysis> graphicsAnalysis;
                HRESULT hr = getDebugInterface(0, __uuidof(IDXGraphicsAnalysis),
                                               reinterpret_cast<void**>(graphicsAnalysis.GetAddressOf()));
                m_pixCaptureAvailable = SUCCEEDED(hr) && graphicsAnalysis;
                graphicsAnalysis.Reset();
            }
            FreeLibrary(dxgiDebug);
        }
#endif

        if (m_renderDocCaptureAvailable || m_pixCaptureAvailable)
        {
            m_captureStatus = "Capture tools: " + std::string(m_renderDocCaptureAvailable ? "RenderDoc " : "") +
                              std::string(m_pixCaptureAvailable ? "PIX" : "");
        }
        else
        {
            m_captureStatus = "No GPU capture tool API found in this process.";
        }
#else
        m_captureStatus = "Capture availability check is Windows-only.";
#endif
#else
        m_captureStatus = "Capture support hidden in non-dev builds.";
#endif
    }

    void PerformanceProfiler::RenderMemoryProfilerPanel()
    {
        Spark::Ui::SubHeader("Memory Profiler");

        std::lock_guard<std::mutex> lock(m_memoryMutex);
        if (m_memoryCategories.empty())
        {
            Spark::Ui::EmptyState(ICON_FA_MEMORY, "No memory data available");
            return;
        }

        if (Spark::Ui::BeginDataTable("MemoryCategories", 3))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Category");
            ImGui::TableSetupColumn("Allocated (MB)");
            ImGui::TableSetupColumn("Allocations");
            ImGui::TableHeadersRow();
            for (const auto& [category, sample] : m_memoryCategories)
            {
                float mb = static_cast<float>(sample.allocatedBytes) / (1024.0f * 1024.0f);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(category.c_str());
                ImGui::TableNextColumn();
                Spark::Ui::TableNumber("%.2f", mb);
                ImGui::TableNextColumn();
                Spark::Ui::TableNumber("%d", sample.allocationCount);
            }
            ImGui::EndTable();
        }
    }

    void PerformanceProfiler::RenderPerformanceCountersPanel()
    {
        Spark::Ui::SubHeader("Performance Counters");

        if (Spark::Ui::BeginDataTable("CountersTable", 5))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Name");
            ImGui::TableSetupColumn("Current");
            ImGui::TableSetupColumn("Average");
            ImGui::TableSetupColumn("Min/Max");
            ImGui::TableSetupColumn("Unit");
            ImGui::TableHeadersRow();

            for (const auto& counter : m_performanceCounters)
            {
                if (!counter.isActive)
                    continue;
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(counter.name.c_str());
                ImGui::TableSetColumnIndex(1);
                Spark::Ui::TableNumber("%.2f", counter.currentValue);
                ImGui::TableSetColumnIndex(2);
                Spark::Ui::TableNumber("%.2f", counter.averageValue);
                ImGui::TableSetColumnIndex(3);
                Spark::Ui::TableNumber("%.2f / %.2f", counter.minValue, counter.maxValue);
                ImGui::TableSetColumnIndex(4);
                Spark::Ui::SecondaryText("%s", counter.unit.c_str());
            }

            ImGui::EndTable();
        }
    }

    void PerformanceProfiler::RenderOptimizationPanel()
    {
        Spark::Ui::SubHeader("Optimization Suggestions");

        if (m_optimizationSuggestions.empty())
        {
            Spark::Ui::EmptyState(ICON_FA_CHECK_CIRCLE, "No optimization suggestions");
            return;
        }

        for (int i = 0; i < static_cast<int>(m_optimizationSuggestions.size()); ++i)
        {
            const auto& suggestion = m_optimizationSuggestions[i];
            // Priority is spelled out in the text; the status glyph and colour reinforce it.
            const char* priority = "LOW";
            Spark::Ui::Status status = Spark::Ui::Status::Neutral;
            switch (suggestion.priority)
            {
            case OptimizationSuggestion::CRITICAL:
                priority = "CRITICAL";
                status = Spark::Ui::Status::Error;
                break;
            case OptimizationSuggestion::HIGH:
                priority = "HIGH";
                status = Spark::Ui::Status::Warning;
                break;
            case OptimizationSuggestion::MEDIUM:
                priority = "MEDIUM";
                status = Spark::Ui::Status::Info;
                break;
            default:
                break;
            }
            Spark::Ui::StatusText(status, "[%s] %s", priority, suggestion.title.c_str());
            ImGui::Indent();
            ImGui::PushTextWrapPos(0.0f);
            Spark::Ui::SecondaryText("%s", suggestion.description.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Unindent();
            if (suggestion.isAutomatable && Spark::Ui::SecondaryButton(("Apply##" + std::to_string(i)).c_str()))
            {
                ApplyOptimization(i);
            }
            ImGui::Separator();
        }
    }

    void PerformanceProfiler::RenderConfigurationPanel()
    {
        Spark::Ui::SubHeader("Profiler Configuration");

        ImGui::Checkbox("CPU Profiling", &m_config.enableCPUProfiling);
        ImGui::Checkbox("GPU Profiling", &m_config.enableGPUProfiling);
        ImGui::Checkbox("Memory Profiling", &m_config.enableMemoryProfiling);
        ImGui::Checkbox("Deep Profiling", &m_config.enableDeepProfiling);
        ImGui::SliderFloat("Target FPS", &m_config.targetFrameRate, 30.0f, 144.0f);
    }

    void PerformanceProfiler::UpdateFrameData(float deltaTime)
    {
        m_currentFrame = std::make_unique<FrameProfileData>();
        m_currentFrame->frameNumber = m_currentFrameNumber;
        m_currentFrame->timestamp = std::chrono::steady_clock::now();
        m_currentFrame->gpuTimestampQueriesSupported = m_timestampSupported;
        m_currentFrame->gpuPipelineStatsSupported = m_pipelineStatsSupported;
        m_currentFrame->gpuProfilerBackend = m_gpuBackendName;
        m_currentFrame->gpuProfilerStatus = m_gpuSupportStatus;

        // The real frame clock. Previously frameTime came only from CalculateStatistics averaging a history
        // seeded from frameTime itself, so it was structurally 0 and every derived readout, suggestion and
        // export was fabricated.
        m_currentFrame->frameTime = FrameMilliseconds(deltaTime);
        m_currentFrame->fps = FramesPerSecond(m_currentFrame->frameTime);
        const float targetFrameTime = FramesPerSecond(m_config.targetFrameRate);
        m_currentFrame->targetFrameTime = targetFrameTime > 0.0f ? targetFrameTime : 16.67f;
        m_currentFrame->isPerformanceTarget =
            m_currentFrame->frameTime > 0.0f && m_currentFrame->frameTime <= m_currentFrame->targetFrameTime;
        if (m_currentFrame->frameTime > 0.0f)
        {
            m_hasFrameSample = true;
        }

        ProcessGPUQueries();
        UpdateMemoryTracking();

        // History is appended before the aggregates are computed, so this frame is part of its own window.
        auto historyFrame = std::make_unique<FrameProfileData>();
        historyFrame->frameNumber = m_currentFrame->frameNumber;
        historyFrame->timestamp = m_currentFrame->timestamp;
        historyFrame->frameTime = m_currentFrame->frameTime;
        historyFrame->fps = m_currentFrame->fps;
        AppendProfilerSample(m_frameHistory, m_config.maxFrameHistory, std::move(historyFrame));

        CalculateStatistics();
        AnalyzePerformance();
    }

    void PerformanceProfiler::AnalyzePerformance()
    {
        DetectCPUBottlenecks();
        DetectGPUBottlenecks();
        DetectMemoryBottlenecks();
        GenerateOptimizationSuggestions();
        m_lastAnalysisTime = std::chrono::steady_clock::now();
    }

    void PerformanceProfiler::GenerateOptimizationSuggestions()
    {
        m_optimizationSuggestions.clear();

        if (!m_currentFrame)
            return;

        const float targetFrameTime = m_currentFrame->targetFrameTime;

        // Check frame time budget
        if (m_currentFrame->frameTime > targetFrameTime * 1.5f)
        {
            OptimizationSuggestion suggestion;
            suggestion.priority = OptimizationSuggestion::CRITICAL;
            suggestion.title = "Frame time significantly exceeds budget";
            suggestion.description = "Current frame time (" + std::to_string(m_currentFrame->frameTime) +
                                     "ms) is over 150% of target (" + std::to_string(targetFrameTime) + "ms).";
            suggestion.category = "Performance";
            suggestion.estimatedGain =
                ((m_currentFrame->frameTime - targetFrameTime) / m_currentFrame->frameTime) * 100.0f;
            suggestion.steps = {"Profile CPU and GPU to identify bottleneck", "Reduce scene complexity",
                                "Optimize hot paths"};
            m_optimizationSuggestions.push_back(suggestion);
        }
        else if (m_currentFrame->frameTime > targetFrameTime)
        {
            OptimizationSuggestion suggestion;
            suggestion.priority = OptimizationSuggestion::HIGH;
            suggestion.title = "Frame time exceeds budget";
            suggestion.description = "Current frame time exceeds target by " +
                                     std::to_string(m_currentFrame->frameTime - targetFrameTime) + "ms.";
            suggestion.category = "Performance";
            suggestion.estimatedGain =
                ((m_currentFrame->frameTime - targetFrameTime) / m_currentFrame->frameTime) * 100.0f;
            suggestion.steps = {"Identify most expensive operations", "Consider LOD adjustments", "Batch draw calls"};
            m_optimizationSuggestions.push_back(suggestion);
        }

        // Check draw calls
        if (m_currentFrame->drawCalls > 2000)
        {
            OptimizationSuggestion suggestion;
            suggestion.priority =
                m_currentFrame->drawCalls > 5000 ? OptimizationSuggestion::HIGH : OptimizationSuggestion::MEDIUM;
            suggestion.title = "High draw call count";
            suggestion.description = "Draw call count (" + std::to_string(m_currentFrame->drawCalls) +
                                     ") is high. Consider batching or instancing.";
            suggestion.category = "Rendering";
            suggestion.estimatedGain = 15.0f;
            suggestion.steps = {"Enable draw call batching", "Use GPU instancing for repeated objects",
                                "Merge static meshes"};
            m_optimizationSuggestions.push_back(suggestion);
        }

        // Check memory usage
        size_t totalMem = m_currentFrame->systemMemoryUsage + m_currentFrame->videoMemoryUsage;
        if (totalMem > m_config.memoryBudget * 0.9)
        {
            OptimizationSuggestion suggestion;
            suggestion.priority =
                totalMem > m_config.memoryBudget ? OptimizationSuggestion::CRITICAL : OptimizationSuggestion::HIGH;
            suggestion.title = "Memory usage approaching budget";
            float memMB = static_cast<float>(totalMem) / (1024.0f * 1024.0f);
            float budgetMB = static_cast<float>(m_config.memoryBudget) / (1024.0f * 1024.0f);
            suggestion.description = "Using " + std::to_string(static_cast<int>(memMB)) + "MB of " +
                                     std::to_string(static_cast<int>(budgetMB)) + "MB budget.";
            suggestion.category = "Memory";
            suggestion.estimatedGain = 5.0f;
            suggestion.steps = {"Review texture resolutions", "Unload unused assets", "Use streaming"};
            m_optimizationSuggestions.push_back(suggestion);
        }

        // Add bottleneck-driven suggestions
        for (const auto& bottleneck : m_detectedBottlenecks)
        {
            if (bottleneck.severity > m_config.bottleneckThreshold)
            {
                OptimizationSuggestion suggestion;
                suggestion.priority =
                    bottleneck.severity > 0.9f ? OptimizationSuggestion::CRITICAL : OptimizationSuggestion::HIGH;
                suggestion.title = bottleneck.description;
                suggestion.description = bottleneck.recommendation;
                suggestion.category = "Bottleneck";
                suggestion.estimatedGain = bottleneck.severity * 20.0f;
                suggestion.steps = bottleneck.optimizationHints;
                m_optimizationSuggestions.push_back(suggestion);
            }
        }
    }

    void PerformanceProfiler::DetectCPUBottlenecks()
    {
        if (!m_currentFrame)
            return;

        // Check if CPU-bound: cpuTime significantly higher than gpuTime
        if (m_currentFrame->cpuTime > m_config.cpuBudget)
        {
            PerformanceBottleneck bottleneck;
            bottleneck.type = PerformanceBottleneck::CPU_BOUND;
            bottleneck.description = "CPU bound - CPU time exceeds budget";
            bottleneck.recommendation = "Optimize game logic, reduce physics complexity, or offload work to GPU.";
            bottleneck.severity = std::min(1.0f, m_currentFrame->cpuTime / (m_config.cpuBudget * 2.0f));
            bottleneck.confidence = 0.8f;
            bottleneck.affectedSystems = {"Game Logic", "Physics", "AI"};
            bottleneck.optimizationHints = {"Profile CPU samples to find hot functions",
                                            "Consider multithreading for expensive operations",
                                            "Reduce update frequency for non-critical systems"};

            // Look for expensive CPU samples
            if (!m_currentFrame->cpuSamples.empty())
            {
                for (const auto& sample : m_currentFrame->cpuSamples)
                {
                    if (sample->duration > m_config.cpuBudget * 0.5f)
                    {
                        bottleneck.optimizationHints.push_back("Hot function: " + sample->name + " (" +
                                                               std::to_string(static_cast<int>(sample->duration)) +
                                                               "ms)");
                    }
                }
            }

            m_detectedBottlenecks.push_back(bottleneck);
        }
    }

    void PerformanceProfiler::DetectGPUBottlenecks()
    {
        if (!m_currentFrame)
            return;

        if (m_currentFrame->gpuTime > m_config.gpuBudget)
        {
            PerformanceBottleneck bottleneck;
            bottleneck.type = PerformanceBottleneck::GPU_BOUND;
            bottleneck.description = "GPU bound - GPU time exceeds budget";
            bottleneck.recommendation = "Reduce rendering complexity, optimize shaders, or lower resolution.";
            bottleneck.severity = std::min(1.0f, m_currentFrame->gpuTime / (m_config.gpuBudget * 2.0f));
            bottleneck.confidence = 0.8f;
            bottleneck.affectedSystems = {"Rendering", "Post-Processing", "Shadows"};
            bottleneck.optimizationHints = {"Reduce shadow map resolution", "Use simpler shaders for distant objects",
                                            "Implement occlusion culling", "Reduce post-processing passes"};
            m_detectedBottlenecks.push_back(bottleneck);
        }

        // Check for excessive draw calls causing overhead
        if (m_currentFrame->drawCalls > 3000 && m_currentFrame->gpuTime > m_config.gpuBudget * 0.7f)
        {
            PerformanceBottleneck bottleneck;
            bottleneck.type = PerformanceBottleneck::VERTEX_BOUND;
            bottleneck.description = "Excessive draw call overhead";
            bottleneck.recommendation = "Batch draw calls, use instancing, merge static geometry.";
            bottleneck.severity = std::min(1.0f, static_cast<float>(m_currentFrame->drawCalls) / 5000.0f);
            bottleneck.confidence = 0.7f;
            bottleneck.affectedSystems = {"Rendering Pipeline"};
            bottleneck.optimizationHints = {"Enable hardware instancing", "Merge static meshes",
                                            "Use indirect draw calls"};
            m_detectedBottlenecks.push_back(bottleneck);
        }
    }

    void PerformanceProfiler::DetectMemoryBottlenecks()
    {
        std::lock_guard<std::mutex> lock(m_memoryMutex);

        size_t totalAllocated = 0;
        int totalAllocations = 0;
        for (const auto& [category, sample] : m_memoryCategories)
        {
            totalAllocated += sample.allocatedBytes;
            totalAllocations += sample.allocationCount;
        }

        if (totalAllocated > m_config.memoryBudget * 0.85)
        {
            PerformanceBottleneck bottleneck;
            bottleneck.type = PerformanceBottleneck::MEMORY_BOUND;
            bottleneck.description = "Memory usage approaching budget limit";
            float usageMB = static_cast<float>(totalAllocated) / (1024.0f * 1024.0f);
            float budgetMB = static_cast<float>(m_config.memoryBudget) / (1024.0f * 1024.0f);
            bottleneck.recommendation = "Current usage: " + std::to_string(static_cast<int>(usageMB)) + "MB / " +
                                        std::to_string(static_cast<int>(budgetMB)) + "MB budget.";
            bottleneck.severity =
                std::min(1.0f, static_cast<float>(totalAllocated) / static_cast<float>(m_config.memoryBudget));
            bottleneck.confidence = 0.9f;
            bottleneck.affectedSystems = {"Memory Management"};

            // Identify largest categories
            for (const auto& [category, sample] : m_memoryCategories)
            {
                float categoryMB = static_cast<float>(sample.allocatedBytes) / (1024.0f * 1024.0f);
                if (categoryMB > 100.0f)
                {
                    bottleneck.optimizationHints.push_back(category + ": " +
                                                           std::to_string(static_cast<int>(categoryMB)) + "MB");
                }
            }

            m_detectedBottlenecks.push_back(bottleneck);
        }

        // Check for excessive allocation frequency (potential GC pressure / fragmentation)
        if (totalAllocations > 10000)
        {
            PerformanceBottleneck bottleneck;
            bottleneck.type = PerformanceBottleneck::MEMORY_BOUND;
            bottleneck.description = "High allocation frequency detected";
            bottleneck.recommendation = "Use object pools or arena allocators to reduce allocation overhead.";
            bottleneck.severity = std::min(1.0f, static_cast<float>(totalAllocations) / 50000.0f);
            bottleneck.confidence = 0.6f;
            bottleneck.affectedSystems = {"Memory Management", "CPU"};
            bottleneck.optimizationHints = {"Implement object pooling", "Use stack allocators for temporary data",
                                            "Reduce per-frame allocations"};
            m_detectedBottlenecks.push_back(bottleneck);
        }
    }

    void PerformanceProfiler::ProcessGPUQueries()
    {
        if (!m_currentFrame)
        {
            m_currentFrame = std::make_unique<FrameProfileData>();
            m_currentFrame->gpuTimestampQueriesSupported = m_timestampSupported;
            m_currentFrame->gpuPipelineStatsSupported = m_pipelineStatsSupported;
            m_currentFrame->gpuProfilerBackend = m_gpuBackendName;
            m_currentFrame->gpuProfilerStatus = m_gpuSupportStatus;
        }
        m_currentFrame->gpuSamples.clear();

#ifdef SPARK_PLATFORM_WINDOWS
        // Collect results from D3D11 timestamp queries
        if (m_context && m_disjointActive && m_disjointQuery)
        {
            // End the disjoint query for this frame
            m_context->End(m_disjointQuery.Get());
            m_disjointActive = false;

            // Retrieve the disjoint query data (contains GPU frequency)
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjointData = {};
            HRESULT hr = m_context->GetData(m_disjointQuery.Get(), &disjointData, sizeof(disjointData),
                                            D3D11_ASYNC_GETDATA_DONOTFLUSH);

            if (SUCCEEDED(hr) && !disjointData.Disjoint && disjointData.Frequency > 0)
            {
                // Collect timestamp results for all completed query pairs
                for (auto it = m_pendingGPUQueries.begin(); it != m_pendingGPUQueries.end();)
                {
                    auto& queryPair = *it;
                    if (!queryPair.begun || !queryPair.ended)
                    {
                        ++it;
                        continue;
                    }

                    UINT64 beginTimestamp = 0;
                    UINT64 endTimestamp = 0;

                    HRESULT hrBegin = m_context->GetData(queryPair.beginQuery.Get(), &beginTimestamp, sizeof(UINT64),
                                                         D3D11_ASYNC_GETDATA_DONOTFLUSH);
                    HRESULT hrEnd = m_context->GetData(queryPair.endQuery.Get(), &endTimestamp, sizeof(UINT64),
                                                       D3D11_ASYNC_GETDATA_DONOTFLUSH);

                    if (SUCCEEDED(hrBegin) && SUCCEEDED(hrEnd) && endTimestamp > beginTimestamp)
                    {
                        float durationMs = static_cast<float>(endTimestamp - beginTimestamp) /
                                           static_cast<float>(disjointData.Frequency) * 1000.0f;

                        GPUProfileSample sample;
                        sample.name = queryPair.name;
                        sample.shaderName = queryPair.shaderName;
                        sample.startTimestamp = beginTimestamp;
                        sample.endTimestamp = endTimestamp;
                        sample.duration = durationMs;
                        sample.depth = queryPair.depth;

                        auto sampleIt = m_activeGPUSamples.find(queryPair.name);
                        if (sampleIt != m_activeGPUSamples.end())
                        {
                            sample.drawCalls = sampleIt->second.drawCalls;
                        }

                        m_currentFrame->gpuSamples.push_back(sample);
                        it = m_pendingGPUQueries.erase(it);
                        continue;
                    }

                    ++it;
                }
            }
            else
            {
                // Disjoint or failed — discard all pending queries
                m_pendingGPUQueries.clear();
            }
        }

        if (m_context && m_pipelineStatsActive && m_pipelineStatsQuery)
        {
            m_context->End(m_pipelineStatsQuery.Get());
            m_pipelineStatsActive = false;

            D3D11_QUERY_DATA_PIPELINE_STATISTICS stats = {};
            HRESULT statsHr =
                m_context->GetData(m_pipelineStatsQuery.Get(), &stats, sizeof(stats), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (SUCCEEDED(statsHr))
            {
                m_currentFrame->pipelineIAVertices = stats.IAVertices;
                m_currentFrame->pipelineIAPrimitives = stats.IAPrimitives;
                m_currentFrame->pipelineVSInvocations = stats.VSInvocations;
                m_currentFrame->pipelinePSInvocations = stats.PSInvocations;
                m_currentFrame->pipelineCSInvocations = stats.CSInvocations;
                m_currentFrame->pipelineCInvocations = stats.CInvocations;
                m_currentFrame->pipelineCPrimitives = stats.CPrimitives;
            }
        }
#endif // SPARK_PLATFORM_WINDOWS

        // Fallback: process any samples with manually-set timestamps (non-D3D11 path)
        for (auto& [name, sample] : m_activeGPUSamples)
        {
            if (sample.endTimestamp > sample.startTimestamp)
            {
                sample.duration =
                    static_cast<float>(sample.endTimestamp - sample.startTimestamp) / 1000000.0f; // ns to ms
                if (sample.duration > 0.0f)
                {
                    m_currentFrame->gpuSamples.push_back(sample);
                }
            }
        }

        // Calculate total GPU time from all collected samples
        float totalGpuTime = 0.0f;
        for (const auto& sample : m_currentFrame->gpuSamples)
        {
            totalGpuTime += sample.duration;
        }
        m_currentFrame->gpuTime = totalGpuTime;
    }

    void PerformanceProfiler::UpdateMemoryTracking()
    {
        std::lock_guard<std::mutex> lock(m_memoryMutex);

        if (!m_currentFrame)
            return;

        // Update frame memory statistics from categories
        size_t totalSystem = 0;
        size_t totalVideo = 0;

        for (auto& [category, sample] : m_memoryCategories)
        {
            sample.timestamp = std::chrono::steady_clock::now();

            // Track peak usage
            if (sample.allocatedBytes > sample.peakBytes)
            {
                sample.peakBytes = sample.allocatedBytes;
            }

            // Categorize memory into system vs video
            if (category == "Textures" || category == "Shaders" || category == "RenderTargets" || category == "GPU")
            {
                totalVideo += sample.allocatedBytes;
            }
            else
            {
                totalSystem += sample.allocatedBytes;
            }

            // Add to frame memory samples
            m_currentFrame->memorySamples.push_back(sample);
        }

        m_currentFrame->systemMemoryUsage = totalSystem;
        m_currentFrame->videoMemoryUsage = totalVideo;
        m_currentFrame->activeObjects = static_cast<int>(m_memoryAllocations.size());
    }

    void PerformanceProfiler::CalculateStatistics()
    {
        if (m_frameHistory.empty())
            return;

        // Calculate aggregate statistics over recent history
        int windowSize = std::min(static_cast<int>(m_frameHistory.size()), m_config.analysisWindowSize);
        if (windowSize <= 0)
            return; // a non-positive configured window would divide by zero below
        int startIdx = static_cast<int>(m_frameHistory.size()) - windowSize;

        double sumFrameTime = 0.0;
        float minFrameTime = FLT_MAX, maxFrameTime = 0.0f;
        std::vector<float> frameTimes;
        frameTimes.reserve(static_cast<size_t>(windowSize));

        for (int i = startIdx; i < static_cast<int>(m_frameHistory.size()); ++i)
        {
            const auto& frame = m_frameHistory[i];
            if (!frame || !std::isfinite(frame->frameTime) || frame->frameTime <= 0.0f)
            {
                continue;
            }
            sumFrameTime += frame->frameTime;
            if (frame->frameTime < minFrameTime)
            {
                minFrameTime = frame->frameTime;
            }
            if (frame->frameTime > maxFrameTime)
            {
                maxFrameTime = frame->frameTime;
            }
            frameTimes.push_back(frame->frameTime);
        }

        std::sort(frameTimes.begin(), frameTimes.end());
        const size_t sampleCount = frameTimes.size();
        const auto percentile = [&frameTimes, sampleCount](float fraction)
        {
            if (sampleCount == 0)
            {
                return 0.0f;
            }
            size_t index = static_cast<size_t>(static_cast<float>(sampleCount) * fraction);
            if (index >= sampleCount)
            {
                index = sampleCount - 1;
            }
            return frameTimes[index];
        };

        // Aggregates are display values only. Writing them back into m_currentFrame is what closed the
        // frame-time feedback loop that made every reading 0.
        m_avgFrameTime = sampleCount == 0 ? 0.0f : static_cast<float>(sumFrameTime / static_cast<double>(sampleCount));
        m_avgFps = FramesPerSecond(m_avgFrameTime);
        m_minFrameTime = sampleCount == 0 ? 0.0f : minFrameTime;
        m_maxFrameTime = maxFrameTime;
        m_p50FrameTime = percentile(0.50f);
        m_p95FrameTime = percentile(0.95f);
        m_p99FrameTime = percentile(0.99f);

        // Clear and regenerate bottlenecks
        m_detectedBottlenecks.clear();
    }

    void PerformanceProfiler::RenderCPUSampleHierarchy(const CPUProfileSample* sample, int depth)
    {
        if (!sample)
            return;

        // Monospace keeps the depth indent and the timings column-aligned.
        std::string indent(depth * 2, ' ');
        Spark::Ui::MonoText("%s%s: %.3f ms (self: %.3f ms)", indent.c_str(), sample->name.c_str(),
                            sample->GetTotalTime(), sample->GetSelfTime());

        for (const auto& child : sample->children)
        {
            RenderCPUSampleHierarchy(child.get(), depth + 1);
        }
    }

    void PerformanceProfiler::RenderPerformanceGraph(const PerformanceCounter& counter, const XMFLOAT2& size)
    {
        if (counter.history.empty())
            return;

        std::vector<float> data(counter.history.begin(), counter.history.end());
        ImGui::PlotLines(("##" + counter.name).c_str(), data.data(), static_cast<int>(data.size()), 0, nullptr,
                         counter.minValue, counter.maxValue, ImVec2(size.x, size.y));
    }

} // namespace SparkEditor
