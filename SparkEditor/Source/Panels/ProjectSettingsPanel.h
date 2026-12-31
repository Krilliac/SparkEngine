/**
 * @file ProjectSettingsPanel.h
 * @brief Per-user runtime settings and graphics preset editor
 */

#pragma once

#include "../Core/EditorPanel.h"
#include <memory>

namespace SparkEditor
{
    class GraphicsPresetPreview;
    class GraphicsPresetProfile;

    /**
     * @brief Panel for editing engine and project settings via tabbed UI
     *
     * Wraps the engine's EngineSettings singleton, exposing all settings
     * categories (Graphics, Audio, Physics, AI, Gameplay, etc.) as
     * editable tabs with explicit per-user save and reload.
     */
    class ProjectSettingsPanel : public EditorPanel
    {
      public:
        ProjectSettingsPanel();
        ~ProjectSettingsPanel() override;

        bool Initialize() override;
        void Update(float deltaTime) override;
        void Render() override;
        void Shutdown() override;

      private:
        void RenderToolbar();
        void MarkQualityEdited();
        void RenderGraphicsTab();
        void RenderRenderingTab();
        void RenderPostProcessingTab();
        void RenderAudioTab();
        void RenderControlsTab();
        void RenderPhysicsTab();
        void RenderAITab();
        void RenderPlayerTab();
        void RenderGameplayTab();
        void RenderCameraTab();
        void RenderNetworkTab();
        void RenderScriptingTab();
        void RenderAnimationTab();
        void RenderEditorTab();
        void RenderLoggingTab();
        void RenderAccessibilityTab();
        void RenderVRTab();
        void RenderDestructionDialogueTab();
        void RenderModdingLocalizationTab();
        void RenderSaveReplayTab();
        void RenderParticlesDecalsTab();
        void RenderMemoryTab();
        void RenderOnlineServicesTab();
        void RenderProjectInfoTab();

        std::unique_ptr<GraphicsPresetProfile> m_profile;
        std::unique_ptr<GraphicsPresetPreview> m_preview;
        bool m_modified = false;
    };

} // namespace SparkEditor
