/**
 * @file AdvancedAssetPipelineUI.cpp
 * @brief UI rendering methods for the AdvancedAssetPipeline
 *
 * Split from AdvancedAssetPipeline.cpp for maintainability.
 */

#include "AdvancedAssetPipeline.h"
#include "AssetDatabaseText.h"
#include "Utils/LogMacros.h"
#include <imgui.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "SparkUI/Widgets.h"

namespace fs = std::filesystem;

namespace SparkEditor
{

    namespace
    {
        /// @brief Status colour and glyph for a processing state; the state's word is always printed beside it.
        Spark::Ui::Status StatusForProcessing(ProcessingStatus status)
        {
            switch (status)
            {
            case ProcessingStatus::COMPLETED:
                return Spark::Ui::Status::Success;
            case ProcessingStatus::FAILED:
                return Spark::Ui::Status::Error;
            case ProcessingStatus::PROCESSING:
                return Spark::Ui::Status::Info;
            case ProcessingStatus::CANCELLED:
                return Spark::Ui::Status::Warning;
            case ProcessingStatus::PENDING:
            case ProcessingStatus::SKIPPED:
                break;
            }
            return Spark::Ui::Status::Neutral;
        }
    } // namespace

    // =========================================================================
    // Private methods
    // =========================================================================

    void AdvancedAssetPipeline::RenderAssetList()
    {
        // Search filter
        static char searchBuf[256] = {};
        Spark::Ui::SearchField("AssetSearch", searchBuf, sizeof(searchBuf), "Search assets");
        m_searchFilter = searchBuf;

        // Type filter combo
        const char* typeNames[] = {"All",   "Texture",   "Mesh",   "Material", "Shader",
                                   "Audio", "Animation", "Script", "Font"};
        int currentType = static_cast<int>(m_typeFilter);
        if (ImGui::Combo("Type Filter", &currentType, typeNames, IM_ARRAYSIZE(typeNames)))
        {
            m_typeFilter = static_cast<AssetType>(currentType);
        }

        ImGui::Separator();

        // Scan directory button
        if (ImGui::Button("Scan Asset Directory"))
        {
            SPARK_LOG_INFO(Spark::LogCategory::Editor, "User triggered asset directory scan");
            std::string assetDirectory;
            {
                std::lock_guard<std::mutex> lock(m_settingsMutex);
                assetDirectory = m_assetDirectory;
            }
            ScanDirectory(assetDirectory, true);
        }

        ImGui::SameLine();
        if (ImGui::Button("Refresh All"))
        {
            std::vector<std::string> paths;
            {
                std::lock_guard<std::mutex> lock(m_metadataMutex);
                paths.reserve(m_assetMetadata.size());
                for (const auto& [path, metadata] : m_assetMetadata)
                {
                    paths.push_back(path);
                }
            }
            for (const auto& path : paths)
            {
                RefreshAssetMetadata(path);
            }
        }

        ImGui::Separator();

        // Asset table
        if (Spark::Ui::BeginDataTable("AssetTable", 4, ImGuiTableFlags_BordersOuter))
        {
            ImGui::TableSetupColumn("Name");
            ImGui::TableSetupColumn("Type");
            ImGui::TableSetupColumn("Status");
            ImGui::TableSetupColumn("Size");
            ImGui::TableHeadersRow();

            std::lock_guard<std::mutex> lock(m_metadataMutex);
            for (const auto& [path, metadata] : m_assetMetadata)
            {
                // Apply search filter
                if (!m_searchFilter.empty())
                {
                    if (!path.contains(m_searchFilter))
                    {
                        continue;
                    }
                }

                // Apply type filter
                if (m_typeFilter != AssetType::UNKNOWN && metadata.type != m_typeFilter)
                {
                    continue;
                }

                ImGui::TableNextRow();

                ImGui::TableSetColumnIndex(0);
                const fs::path fsPath(path);
                bool isSelected = (m_selectedAsset == path);
                if (ImGui::Selectable(fsPath.filename().string().c_str(), isSelected,
                                      ImGuiSelectableFlags_SpanAllColumns))
                {
                    m_selectedAsset = path;
                }

                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%s", metadata.processorName.c_str());

                ImGui::TableSetColumnIndex(2);
                const char* statusNames[] = {"Pending", "Processing", "Completed", "Failed", "Skipped", "Cancelled"};
                int statusIdx = static_cast<int>(metadata.status);
                if (statusIdx >= 0 && statusIdx < 6)
                {
                    Spark::Ui::StatusText(StatusForProcessing(metadata.status), "%s", statusNames[statusIdx]);
                }

                ImGui::TableSetColumnIndex(3);
                if (metadata.sourceFileSize > 1024 * 1024)
                {
                    Spark::Ui::TableNumber("%.2f MB",
                                           static_cast<float>(metadata.sourceFileSize) / (1024.0f * 1024.0f));
                }
                else if (metadata.sourceFileSize > 1024)
                {
                    Spark::Ui::TableNumber("%.2f KB", static_cast<float>(metadata.sourceFileSize) / 1024.0f);
                }
                else
                {
                    Spark::Ui::TableNumber("%zu B", metadata.sourceFileSize);
                }
            }

            ImGui::EndTable();
        }
    }

    void AdvancedAssetPipeline::RenderProcessingQueue()
    {
        Spark::Ui::SubHeader("Processing Queue");

        std::lock_guard<std::mutex> lock(m_queueMutex);
        ImGui::Text("Jobs in queue: %d", static_cast<int>(m_processingQueue.size()));
        ImGui::Text("Processing threads: %d", static_cast<int>(m_processingThreads.size()));

        ImGui::Separator();

        // Thread count adjustment
        int threadCount = m_maxProcessingThreads;
        if (ImGui::SliderInt("Thread Count", &threadCount, 1, 16))
        {
            // Note: cannot call SetProcessingThreadCount here while holding the queue lock.
            // Instead we just update the desired count; actual thread changes happen on next frame.
            m_maxProcessingThreads = threadCount;
        }

        ImGui::Separator();

        // Display queue contents (we can only peek at the top)
        if (!m_processingQueue.empty())
        {
            const auto& topJob = m_processingQueue.top();
            ImGui::Text("Next job: %s", fs::path(topJob.assetPath).filename().string().c_str());
            ImGui::Text("Priority: %d", topJob.priority);
        }
        else
        {
            Spark::Ui::SecondaryText("Queue is empty.");
        }
    }

    void AdvancedAssetPipeline::RenderBatchOperations()
    {
        Spark::Ui::SubHeader("Batch Operations");

        std::vector<std::pair<uint32_t, BatchOperation>> snapshots;
        {
            std::lock_guard<std::mutex> lock(m_batchMutex);
            snapshots.reserve(m_batchOperations.size());
            for (const auto& [id, batch] : m_batchOperations)
                snapshots.emplace_back(id, batch);
        }

        if (snapshots.empty())
        {
            Spark::Ui::EmptyState(nullptr, "No batch operations.");
            return;
        }

        uint32_t cancelID = 0;
        for (const auto& [id, batch] : snapshots)
        {
            ImGui::PushID(static_cast<int>(id));

            ImGui::Text("%s (ID: %u)", batch.name.c_str(), id);
            ImGui::ProgressBar(batch.progress, ImVec2(-1.0f, 0.0f), batch.isActive ? "Processing..." : "Complete");
            ImGui::Text("Progress: %d / %d assets", batch.completedAssets, batch.totalAssets);

            if (batch.isActive)
            {
                if (ImGui::Button("Cancel"))
                    cancelID = id;
            }

            ImGui::Separator();
            ImGui::PopID();
        }

        if (cancelID != 0)
            CancelBatchOperation(cancelID);
    }

    void AdvancedAssetPipeline::RenderAssetInspector()
    {
        Spark::Ui::SubHeader("Asset Inspector");

        if (m_selectedAsset.empty())
        {
            Spark::Ui::EmptyState(nullptr, "No asset selected.", "Select an asset from the Assets tab.");
            return;
        }

        // Reprocess and Refresh Metadata both need the same mutex.
        AssetMetadata metadata;
        {
            std::lock_guard<std::mutex> lock(m_metadataMutex);
            auto it = m_assetMetadata.find(m_selectedAsset);
            if (it == m_assetMetadata.end())
            {
                Spark::Ui::StatusText(Spark::Ui::Status::Warning, "Asset not found in metadata cache.");
                return;
            }
            metadata = it->second;
        }

        Spark::Ui::KeyValue("GUID:", "%s", metadata.guid.c_str());
        Spark::Ui::KeyValue("Source:", "%s", metadata.sourceFilePath.c_str());
        Spark::Ui::KeyValue("Processed:", "%s", metadata.processedFilePath.c_str());
        Spark::Ui::KeyValue("Type:", "%d", static_cast<int>(metadata.type));
        Spark::Ui::KeyValue("Processor:", "%s", metadata.processorName.c_str());

        ImGui::Separator();

        Spark::Ui::KeyValue("Source size:", "%zu bytes", metadata.sourceFileSize);
        Spark::Ui::KeyValue("Processed size:", "%zu bytes", metadata.processedFileSize);
        Spark::Ui::KeyValue("Processing time:", "%.3f seconds", metadata.processingTime);

        const char* statusNames[] = {"Pending", "Processing", "Completed", "Failed", "Skipped", "Cancelled"};
        int statusIdx = static_cast<int>(metadata.status);
        if (statusIdx >= 0 && statusIdx < 6)
        {
            Spark::Ui::StatusText(StatusForProcessing(metadata.status), "Status: %s", statusNames[statusIdx]);
        }

        if (!metadata.errorMessage.empty())
        {
            Spark::Ui::StatusText(Spark::Ui::Status::Error, "Error: %s", metadata.errorMessage.c_str());
        }

        Spark::Ui::KeyValue("Checksum:", "%s", metadata.checksum.c_str());

        ImGui::Separator();

        if (!metadata.dependencies.empty())
        {
            ImGui::Text("Dependencies:");
            for (const auto& dep : metadata.dependencies)
            {
                ImGui::BulletText("%s", dep.c_str());
            }
        }

        if (!metadata.dependents.empty())
        {
            ImGui::Text("Dependents:");
            for (const auto& dep : metadata.dependents)
            {
                ImGui::BulletText("%s", dep.c_str());
            }
        }

        if (!metadata.customData.empty())
        {
            ImGui::Separator();
            ImGui::Text("Custom Data:");
            for (const auto& [key, value] : metadata.customData)
            {
                ImGui::Text("  %s: %s", key.c_str(), value.c_str());
            }
        }

        if (metadata.type == AssetType::MESH && metadata.importSettings.meshSettings.previewGeneratedLODs)
        {
            auto lodCountIt = metadata.customData.find("lod.level_count");
            if (lodCountIt != metadata.customData.end())
            {
                Spark::Ui::SubHeader("Auto-LOD Preview");
                ImGui::Text("Profile: %s/%s",
                            metadata.customData.contains("lod.profile_platform")
                                ? metadata.customData.at("lod.profile_platform").c_str()
                                : "Unknown",
                            metadata.customData.contains("lod.profile_quality")
                                ? metadata.customData.at("lod.profile_quality").c_str()
                                : "Unknown");

                std::istringstream triStream(metadata.customData.contains("lod.triangle_counts")
                                                 ? metadata.customData.at("lod.triangle_counts")
                                                 : std::string{});
                std::string triToken;
                int lodIndex = 0;
                while (std::getline(triStream, triToken, ','))
                {
                    if (triToken.empty())
                    {
                        ++lodIndex;
                        continue;
                    }

                    uint32_t tris = 0;
                    if (!ParseAssetNumber(triToken, tris))
                    {
                        ++lodIndex;
                        continue;
                    }
                    float normalized = 1.0f;
                    if (lodIndex > 0 && metadata.customData.contains("lod.level0_triangles"))
                    {
                        uint32_t lod0 = 0;
                        if (ParseAssetNumber(metadata.customData.at("lod.level0_triangles"), lod0) && lod0 > 0)
                        {
                            normalized = std::clamp(static_cast<float>(tris) / static_cast<float>(lod0), 0.0f, 1.0f);
                        }
                    }

                    const std::string label = "LOD" + std::to_string(lodIndex) + " (" + std::to_string(tris) + " tris)";
                    ImGui::ProgressBar(normalized, ImVec2(-1.0f, 0.0f), label.c_str());
                    ++lodIndex;
                }
            }
        }

        ImGui::Separator();

        if (Spark::Ui::PrimaryButton("Reprocess"))
        {
            SPARK_LOG_INFO(Spark::LogCategory::Editor, "Reprocessing asset: %s", m_selectedAsset.c_str());
            AssetImportSettings settings;
            {
                std::lock_guard<std::mutex> lock(m_settingsMutex);
                settings = m_currentImportSettings;
            }
            ProcessAsset(m_selectedAsset, settings);
        }

        ImGui::SameLine();
        if (ImGui::Button("Refresh Metadata"))
        {
            RefreshAssetMetadata(m_selectedAsset);
        }
    }

    void AdvancedAssetPipeline::RenderDependencyViewer()
    {
        Spark::Ui::SubHeader("Dependency Viewer");

        if (m_selectedAsset.empty())
        {
            Spark::Ui::EmptyState(nullptr, "No asset selected.", "Select an asset to view its dependencies.");
            return;
        }

        ImGui::Text("Asset: %s", fs::path(m_selectedAsset).filename().string().c_str());
        ImGui::Separator();

        auto dependencies = m_dependencyGraph.GetDependencies(m_selectedAsset);
        auto dependents = m_dependencyGraph.GetDependents(m_selectedAsset);

        ImGui::Text("Dependencies (%d):", static_cast<int>(dependencies.size()));
        for (const auto& dep : dependencies)
        {
            ImGui::BulletText("%s", fs::path(dep).filename().string().c_str());
        }

        ImGui::Separator();

        ImGui::Text("Dependents (%d):", static_cast<int>(dependents.size()));
        for (const auto& dep : dependents)
        {
            ImGui::BulletText("%s", fs::path(dep).filename().string().c_str());
        }

        ImGui::Separator();

        auto affected = m_dependencyGraph.GetAffectedAssets(m_selectedAsset);
        ImGui::Text("Affected by changes (%d):", static_cast<int>(affected.size()));
        for (const auto& asset : affected)
        {
            ImGui::BulletText("%s", fs::path(asset).filename().string().c_str());
        }

        ImGui::Separator();

        if (ImGui::Button("Detect Circular Dependencies"))
        {
            std::vector<std::string> allAssets;
            {
                std::lock_guard<std::mutex> lock(m_metadataMutex);
                for (const auto& [path, metadata] : m_assetMetadata)
                {
                    allAssets.push_back(path);
                }
            }

            auto cyclic = m_dependencyGraph.DetectCircularDependencies(allAssets);
            if (cyclic.empty())
            {
                // No circular dependencies, good
            }
        }
    }

    void AdvancedAssetPipeline::RenderProcessingStatistics()
    {
        Spark::Ui::SubHeader("Processing Statistics");

        auto stats = GetProcessingStatistics();

        ImGui::Text("Total assets: %d", stats.totalAssets);
        ImGui::Text("Processed: %d", stats.processedAssets);
        ImGui::Text("Failed: %d", stats.failedAssets);
        ImGui::Text("Pending: %d", stats.pendingAssets);

        ImGui::Separator();

        ImGui::Text("Average processing time: %.3f seconds", stats.averageProcessingTime);

        if (stats.totalProcessedSize > 1024 * 1024)
        {
            ImGui::Text("Total processed size: %.2f MB",
                        static_cast<float>(stats.totalProcessedSize) / (1024.0f * 1024.0f));
        }
        else
        {
            ImGui::Text("Total processed size: %zu bytes", stats.totalProcessedSize);
        }

        ImGui::Text("Compression ratio: %.2f", stats.compressionRatio);

        ImGui::Separator();

        // Progress overview bar
        float overallProgress = 0.0f;
        if (stats.totalAssets > 0)
        {
            overallProgress = static_cast<float>(stats.processedAssets) / static_cast<float>(stats.totalAssets);
        }
        ImGui::ProgressBar(overallProgress, ImVec2(-1.0f, 0.0f), "Overall Progress");

        ImGui::Separator();

        if (ImGui::Button("Validate All Assets"))
        {
            SPARK_LOG_INFO(Spark::LogCategory::Editor, "Validating all assets");
            auto invalid = ValidateAllAssets();
            // Results would be shown in a log or status bar
        }

        ImGui::SameLine();
        if (ImGui::Button("Optimize All Assets"))
        {
            SPARK_LOG_INFO(Spark::LogCategory::Editor, "Optimizing all assets");
            OptimizeAllAssets(nullptr);
        }

        ImGui::Separator();

        if (ImGui::Button("Export Database"))
        {
            SPARK_LOG_INFO(Spark::LogCategory::Editor, "Exporting asset database");
            ExportAssetDatabase(m_cacheDirectory + "asset_database.txt");
        }

        ImGui::SameLine();
        if (ImGui::Button("Import Database"))
        {
            SPARK_LOG_INFO(Spark::LogCategory::Editor, "Importing asset database");
            ImportAssetDatabase(m_cacheDirectory + "asset_database.txt");
        }
    }

    void AdvancedAssetPipeline::RenderImportSettings()
    {
        AssetImportSettings settings;
        bool autoProcessOnImport = false;
        {
            std::lock_guard<std::mutex> lock(m_settingsMutex);
            settings = m_currentImportSettings;
            autoProcessOnImport = m_autoProcessOnImport;
        }
        Spark::Ui::SubHeader("Import Settings");

        // Common settings
        ImGui::Checkbox("Enabled", &settings.enabled);
        ImGui::Checkbox("Overwrite Existing", &settings.overwriteExisting);
        ImGui::Checkbox("Auto-Process on Import", &autoProcessOnImport);
        ImGui::Checkbox("Generate Thumbnails", &m_generateThumbnails);

        bool monitoring = m_fileSystemMonitoring;
        if (ImGui::Checkbox("File System Monitoring", &monitoring))
        {
            SetFileSystemMonitoring(monitoring);
        }

        ImGui::Separator();

        // Texture settings
        if (Spark::Ui::SectionHeader("Texture Settings", nullptr, false))
        {
            auto& texSettings = settings.textureSettings;

            const char* formatNames[] = {"Auto", "DXT1", "DXT5", "BC7", "Uncompressed"};
            int format = static_cast<int>(texSettings.format);
            if (ImGui::Combo("Format", &format, formatNames, IM_ARRAYSIZE(formatNames)))
            {
                texSettings.format = static_cast<AssetImportSettings::TextureSettings::Format>(format);
            }

            ImGui::SliderInt("Max Texture Size", &texSettings.maxTextureSize, 64, 8192);
            ImGui::Checkbox("Generate Mip Maps", &texSettings.generateMipMaps);
            ImGui::Checkbox("sRGB", &texSettings.sRGB);
            ImGui::SliderFloat("Compression Quality", &texSettings.compressionQuality, 0.0f, 1.0f);
            ImGui::Checkbox("Alpha Is Transparency", &texSettings.alphaIsTransparency);
        }

        // Mesh settings
        if (Spark::Ui::SectionHeader("Mesh Settings", nullptr, false))
        {
            auto& meshSettings = settings.meshSettings;

            ImGui::Checkbox("Generate Normals", &meshSettings.generateNormals);
            ImGui::Checkbox("Generate Tangents", &meshSettings.generateTangents);
            ImGui::Checkbox("Generate Lightmap UVs", &meshSettings.generateLightmapUVs);
            ImGui::SliderFloat("Normal Smoothing Angle", &meshSettings.normalSmoothingAngle, 0.0f, 180.0f);
            ImGui::Checkbox("Optimize Mesh", &meshSettings.optimizeMesh);
            ImGui::Checkbox("Weld Vertices", &meshSettings.weldVertices);
            ImGui::SliderFloat("Weld Threshold", &meshSettings.weldThreshold, 0.00001f, 0.01f, "%.5f");
            Spark::Ui::SubHeader("Auto LOD");
            ImGui::Checkbox("Auto Generate LODs", &meshSettings.autoGenerateLODs);
            ImGui::Checkbox("Preview Generated LODs", &meshSettings.previewGeneratedLODs);

            const char* platformNames[] = {"Desktop", "Mobile", "Console"};
            int platformIndex = static_cast<int>(meshSettings.lodPlatform);
            if (ImGui::Combo("LOD Platform", &platformIndex, platformNames, IM_ARRAYSIZE(platformNames)))
            {
                meshSettings.lodPlatform = static_cast<LODTargetPlatform>(platformIndex);
            }

            const char* qualityNames[] = {"Low", "Medium", "High", "Ultra"};
            int qualityIndex = static_cast<int>(meshSettings.lodQuality);
            if (ImGui::Combo("LOD Quality", &qualityIndex, qualityNames, IM_ARRAYSIZE(qualityNames)))
            {
                meshSettings.lodQuality = static_cast<LODQualityTier>(qualityIndex);
            }
        }

        // Audio settings
        if (Spark::Ui::SectionHeader("Audio Settings", nullptr, false))
        {
            auto& audioSettings = settings.audioSettings;

            const char* audioFormatNames[] = {"Auto", "WAV", "OGG", "MP3"};
            int audioFormat = static_cast<int>(audioSettings.format);
            if (ImGui::Combo("Audio Format", &audioFormat, audioFormatNames, IM_ARRAYSIZE(audioFormatNames)))
            {
                audioSettings.format = static_cast<AssetImportSettings::AudioSettings::Format>(audioFormat);
            }

            ImGui::SliderInt("Sample Rate", &audioSettings.sampleRate, 8000, 96000);
            ImGui::SliderInt("Bit Depth", &audioSettings.bitDepth, 8, 32);
            ImGui::Checkbox("Force 3D", &audioSettings.force3D);
            ImGui::SliderFloat("Audio Compression Quality", &audioSettings.compressionQuality, 0.0f, 1.0f);
            ImGui::Checkbox("Load in Background", &audioSettings.loadInBackground);
        }

        // Animation settings
        if (Spark::Ui::SectionHeader("Animation Settings", nullptr, false))
        {
            auto& animSettings = settings.animationSettings;

            ImGui::Checkbox("Import Animation", &animSettings.importAnimation);
            ImGui::Checkbox("Optimize Keyframes", &animSettings.optimizeKeyframes);
            ImGui::SliderFloat("Keyframe Reduction", &animSettings.keyframeReduction, 0.0f, 1.0f, "%.3f");
            ImGui::Checkbox("Compress Rotation", &animSettings.compressRotation);
            ImGui::Checkbox("Compress Position", &animSettings.compressPosition);
            ImGui::Checkbox("Compress Scale", &animSettings.compressScale);
        }
        {
            std::lock_guard<std::mutex> lock(m_settingsMutex);
            m_currentImportSettings = std::move(settings);
            m_autoProcessOnImport = autoProcessOnImport;
        }
    }

    void AdvancedAssetPipeline::ProcessingThreadFunction()
    {
        while (!m_shouldStopProcessing.load())
        {
            {
                std::unique_lock<std::mutex> lock(m_queueMutex);
                m_queueCondition.wait(lock,
                                      [this] { return m_shouldStopProcessing.load() || !m_processingQueue.empty(); });
            }

            if (m_shouldStopProcessing.load())
            {
                return;
            }

            ProcessNextJob();
        }
    }

    void AdvancedAssetPipeline::FileSystemMonitoringFunction()
    {
        std::unordered_map<std::string, fs::file_time_type> lastWriteTimes;
        while (!m_shouldStopMonitoring.load())
        {
            fs::path assetDir;
            AssetImportSettings settings;
            bool autoProcessOnImport = false;
            {
                std::lock_guard<std::mutex> lock(m_settingsMutex);
                assetDir = m_assetDirectory;
                settings = m_currentImportSettings;
                autoProcessOnImport = m_autoProcessOnImport;
            }

            std::error_code ec;
            fs::path outputDir;
            if (!settings.outputDirectory.empty())
            {
                outputDir = fs::weakly_canonical(settings.outputDirectory, ec);
                if (ec)
                {
                    // An unresolved output directory cannot be safely excluded.
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
            }
            const auto isOutputPath = [&](const fs::path& path)
            {
                if (outputDir.empty())
                {
                    return false;
                }
                const auto canonical = fs::weakly_canonical(path, ec);
                if (ec)
                {
                    return true;
                }
                const auto mismatch =
                    std::mismatch(outputDir.begin(), outputDir.end(), canonical.begin(), canonical.end());
                return mismatch.first == outputDir.end();
            };

            fs::recursive_directory_iterator entry(assetDir, fs::directory_options::skip_permission_denied, ec);
            const fs::recursive_directory_iterator end;
            while (!ec && entry != end && !m_shouldStopMonitoring.load())
            {
                if (isOutputPath(entry->path()))
                {
                    if (entry->is_directory(ec))
                    {
                        entry.disable_recursion_pending();
                    }
                }
                else if (entry->is_regular_file(ec) && !ec)
                {
                    const std::string filePath = entry->path().string();
                    const auto writeTime = entry->last_write_time(ec);
                    if (!ec)
                    {
                        const auto previous = lastWriteTimes.find(filePath);
                        const bool changed = previous == lastWriteTimes.end() || previous->second != writeTime;
                        lastWriteTimes[filePath] = writeTime;
                        if (changed && autoProcessOnImport && GetProcessorForAsset(filePath))
                        {
                            ProcessAsset(filePath, settings);
                        }
                    }
                }
                if (ec)
                {
                    break;
                }
                entry.increment(ec);
            }

            // Bound shutdown latency while retaining the existing two-second poll interval.
            for (int interval = 0; interval < 20 && !m_shouldStopMonitoring.load(); ++interval)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    }

    bool AdvancedAssetPipeline::ProcessNextJob()
    {
        ProcessingJob job;
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            if (m_processingQueue.empty())
            {
                return false;
            }
            job = m_processingQueue.top();
            m_processingQueue.pop();
        }

        // Find processor for this asset
        AssetProcessor* processor = GetProcessorForAsset(job.assetPath);

        // Create or update metadata
        AssetMetadata metadata;
        {
            std::lock_guard<std::mutex> lock(m_metadataMutex);
            auto it = m_assetMetadata.find(job.assetPath);
            if (it != m_assetMetadata.end())
            {
                metadata = it->second;
            }
            else
            {
                metadata.sourceFilePath = job.assetPath;
                if (metadata.guid.empty())
                {
                    std::hash<std::string> hasher;
                    metadata.guid = std::to_string(hasher(job.assetPath));
                }
            }
            metadata.status = ProcessingStatus::PROCESSING;
            m_assetMetadata[job.assetPath] = metadata;
        }

        // Process the asset
        auto startTime = std::chrono::high_resolution_clock::now();
        bool success = false;
        if (!processor)
        {
            metadata.status = ProcessingStatus::FAILED;
            metadata.errorMessage = "Asset processor disappeared before execution";
        }
        else
        {
            try
            {
                success = processor->Process(metadata, job.settings, nullptr);
            }
            catch (const std::exception& e)
            {
                metadata.errorMessage = std::string("Asset processor threw: ") + e.what();
            }
            catch (...)
            {
                metadata.errorMessage = "Asset processor threw an unknown exception";
            }
        }
        auto endTime = std::chrono::high_resolution_clock::now();

        float elapsed = std::chrono::duration<float>(endTime - startTime).count();
        metadata.processingTime = elapsed;

        if (success && metadata.status != ProcessingStatus::COMPLETED && metadata.status != ProcessingStatus::SKIPPED)
        {
            success = false;
            metadata.errorMessage = "Asset processor returned success without a terminal success status";
        }
        if (success && metadata.status == ProcessingStatus::COMPLETED &&
            (metadata.processedFilePath.empty() || !fs::exists(metadata.processedFilePath)))
        {
            success = false;
            metadata.errorMessage = "Asset processor returned success without producing an artifact";
        }
        if (!success)
        {
            metadata.status = ProcessingStatus::FAILED;
            if (metadata.errorMessage.empty())
                metadata.errorMessage = "Asset processing failed";
        }

        // Update metadata in the cache
        {
            std::lock_guard<std::mutex> lock(m_metadataMutex);
            m_assetMetadata[job.assetPath] = metadata;
        }

        // Invoke completion callback
        if (job.completionCallback)
        {
            try
            {
                job.completionCallback(metadata);
            }
            catch (const std::exception& e)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Asset completion callback threw: %s", e.what());
            }
            catch (...)
            {
                SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Asset completion callback threw");
            }
        }

        return success;
    }

    AssetProcessor* AdvancedAssetPipeline::GetProcessorForAsset(const std::string& assetPath)
    {
        const fs::path path(assetPath);
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        std::lock_guard<std::mutex> lock(m_processorMutex);
        auto it = m_processorMap.find(ext);
        if (it != m_processorMap.end())
        {
            return it->second;
        }
        return nullptr;
    }

    std::string AdvancedAssetPipeline::CalculateChecksum(const std::string& filePath)
    {
        std::ifstream file(filePath, std::ios::binary);
        if (!file.is_open())
        {
            return {};
        }

        // Simple hash: read file contents and compute a hash
        std::size_t hash = 0;
        const std::size_t prime = 0x100000001B3ULL;
        constexpr std::size_t offset = 0xCBF29CE484222325ULL;

        hash = offset;

        char buffer[4096];
        while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0)
        {
            auto bytesRead = file.gcount();
            for (std::streamsize i = 0; i < bytesRead; ++i)
            {
                hash ^= static_cast<std::size_t>(static_cast<unsigned char>(buffer[i]));
                hash *= prime;
            }
        }

        // Convert hash to hex string
        std::ostringstream oss;
        oss << std::hex << hash;
        return oss.str();
    }

    void AdvancedAssetPipeline::UpdateDependencyGraph()
    {
        // Rebuild dependency graph from current metadata
        std::lock_guard<std::mutex> lock(m_metadataMutex);

        for (const auto& [path, metadata] : m_assetMetadata)
        {
            m_dependencyGraph.AddAsset(path);

            for (const auto& dep : metadata.dependencies)
            {
                m_dependencyGraph.AddDependency(path, dep);
            }
        }
    }

    bool AdvancedAssetPipeline::SaveMetadata(const AssetMetadata& metadata)
    {
        if (metadata.sourceFilePath.empty())
        {
            return false;
        }

        const fs::path metaPath = fs::path(metadata.sourceFilePath).string() + ".meta";
        std::ofstream file(metaPath.string());
        if (!file.is_open())
        {
            return false;
        }

        file << "GUID=" << metadata.guid << "\n";
        file << "METADATA_VERSION=2\n";
        file << "SOURCE=" << metadata.sourceFilePath << "\n";
        file << "PROCESSED=" << metadata.processedFilePath << "\n";
        file << "TYPE=" << static_cast<int>(metadata.type) << "\n";
        file << "SOURCE_SIZE=" << metadata.sourceFileSize << "\n";
        file << "PROCESSED_SIZE=" << metadata.processedFileSize << "\n";
        file << "STATUS=" << static_cast<int>(metadata.status) << "\n";
        file << "CHECKSUM=" << metadata.checksum << "\n";
        file << "PROCESSOR=" << metadata.processorName << "\n";
        file << "PROCESSING_TIME=" << metadata.processingTime << "\n";

        if (!metadata.errorMessage.empty())
        {
            file << "ERROR=" << metadata.errorMessage << "\n";
        }

        if (!metadata.thumbnailPath.empty())
        {
            file << "THUMBNAIL=" << metadata.thumbnailPath << "\n";
        }

        for (const auto& dep : metadata.dependencies)
        {
            file << "DEPENDENCY=" << dep << "\n";
        }

        for (const auto& [key, value] : metadata.customData)
        {
            file << "CUSTOM_" << key << "=" << value << "\n";
        }

        return true;
    }

    std::unique_ptr<AssetMetadata> AdvancedAssetPipeline::LoadMetadata(const std::string& assetPath)
    {
        const std::string metaPath = assetPath + ".meta";
        std::ifstream file(metaPath);
        if (!file.is_open())
        {
            return nullptr;
        }

        auto metadata = std::make_unique<AssetMetadata>();
        metadata->sourceFilePath = assetPath;

        std::string line;
        while (std::getline(file, line))
        {
            auto eqPos = line.find('=');
            if (eqPos == std::string::npos)
            {
                continue;
            }

            std::string key = line.substr(0, eqPos);
            std::string value = line.substr(eqPos + 1);

            if (key == "GUID")
            {
                metadata->guid = value;
            }
            else if (key == "METADATA_VERSION")
            {
                metadata->customData["metadata.version"] = value;
            }
            else if (key == "SOURCE")
            {
                metadata->sourceFilePath = value;
            }
            else if (key == "PROCESSED")
            {
                metadata->processedFilePath = value;
            }
            else if (key == "TYPE")
            {
                int type = 0;
                if (!ParseAssetNumber(value, type) ||
                    !((type >= 0 && type <= static_cast<int>(AssetType::COMPUTE_SHADER)) ||
                      type == static_cast<int>(AssetType::CUSTOM)))
                {
                    return nullptr;
                }
                metadata->type = static_cast<AssetType>(type);
            }
            else if (key == "SOURCE_SIZE")
            {
                if (!ParseAssetNumber(value, metadata->sourceFileSize))
                {
                    return nullptr;
                }
            }
            else if (key == "PROCESSED_SIZE")
            {
                if (!ParseAssetNumber(value, metadata->processedFileSize))
                {
                    return nullptr;
                }
            }
            else if (key == "STATUS")
            {
                int status = 0;
                if (!ParseAssetNumber(value, status) || status < 0 ||
                    status > static_cast<int>(ProcessingStatus::CANCELLED))
                {
                    return nullptr;
                }
                metadata->status = static_cast<ProcessingStatus>(status);
            }
            else if (key == "CHECKSUM")
            {
                metadata->checksum = value;
            }
            else if (key == "PROCESSOR")
            {
                metadata->processorName = value;
            }
            else if (key == "PROCESSING_TIME")
            {
                if (!ParseAssetNumber(value, metadata->processingTime) || metadata->processingTime < 0.0f)
                {
                    return nullptr;
                }
            }
            else if (key == "ERROR")
            {
                metadata->errorMessage = value;
            }
            else if (key == "THUMBNAIL")
            {
                metadata->thumbnailPath = value;
            }
            else if (key == "DEPENDENCY")
            {
                metadata->dependencies.push_back(value);
            }
            else if (key.rfind("CUSTOM_", 0) == 0)
            {
                std::string customKey = key.substr(7); // Remove "CUSTOM_" prefix
                metadata->customData[customKey] = value;
            }
        }

        return metadata;
    }


} // namespace SparkEditor
