/**
 * @file TerrainEditor.h
 * @brief Terrain editing panel for the Spark Engine Editor
 */

#pragma once

#include "TerrainData.h"
#include <cstdint>
#include <memory>
#include "../Core/EditorPanel.h"

namespace SparkEditor
{
    class EditorDocument;
    struct TerrainRuntimeBinding;

    /**
     * @brief Professional terrain editing system with sculpting, painting, and generation tools.
     */
    class TerrainEditor : public EditorPanel
    {
      public:
        explicit TerrainEditor(EditorDocument* document = nullptr);
        ~TerrainEditor() override;

        bool Initialize() override;
        void Update(float deltaTime) override;
        void Render() override;
        void Shutdown() override;
        bool HandleEvent(const std::string& eventType, void* eventData) override;

        // --- Terrain management ---
        void CreateNewTerrain(float size = 1000.0f, int heightmapResolution = 513,
                              const XMFLOAT3& position = {0, 0, 0});
        bool LoadTerrain(const std::string& filePath);
        bool SaveTerrain(const std::string& filePath);

        /**
         * @brief Project-relative default location for a terrain of the given name.
         *
         * Save and Load both start from this path, so a terrain saved from the panel is where the panel's
         * load field looks for it. Characters that are illegal in a filename are replaced with '_'.
         */
        static std::string DefaultTerrainPath(const std::string& terrainName);

        /// @brief Path of the last file this panel loaded or saved, empty until one succeeds.
        const std::string& GetTerrainFilePath() const { return m_terrainFilePath; }

        // --- Tool interface ---
        void SetCurrentTool(TerrainTool tool)
        {
            m_currentTool = tool;
            m_showHeightmapTools = static_cast<int>(tool) < 10;
            m_showTexturePainting = tool == TerrainTool::PAINT_TEXTURE;
            m_showDetailPlacement = tool == TerrainTool::PAINT_DETAIL || tool == TerrainTool::PAINT_TREES;
            m_showGenerationTools = false;
        }
        TerrainTool GetCurrentTool() const { return m_currentTool; }
        TerrainBrush& GetBrushSettings() { return m_brushSettings; }
        TerrainData* GetCurrentTerrain() const { return m_currentTerrain.get(); }
        void ApplyToolAtPosition(const XMFLOAT3& worldPosition, float strength = 1.0f);

        /// Allocation-free editor-thread query. Returns unit up for invalid geometry or sample coordinates.
        XMFLOAT3 CalculateTerrainNormal(int x, int y) const;

        // --- Undo/redo ---
        void BeginTerrainOperation(TerrainOperation::Type operationType, const std::string& description);
        void EndTerrainOperation();
        void UndoOperation();
        void RedoOperation();

        // --- Generation ---
        void GenerateNoiseHeightmap(int octaves = 6, float frequency = 0.01f, float amplitude = 50.0f,
                                    float lacunarity = 2.0f, float persistence = 0.5f);
        void SmoothTerrain(int iterations = 1, float strength = 0.5f);
        void ApplyErosion(int iterations = 100, float strength = 0.1f, float evaporationRate = 0.02f,
                          float depositionRate = 0.3f);
        void AutoGenerateTexturePlacement(int layerIndex);
        bool RemoveTextureLayer(int index);
        void PlaceDetailMeshes(int detailIndex, const XMFLOAT4& region, float density);

        // --- Mesh/collision rebuild ---
        void UpdateTerrainMesh();
        void UpdateTerrainCollision();

        /**
         * @brief Sync editor terrain data to the engine's ECS TerrainComponent
         *
         * New and Load may bind a runtime preview in the current world. A new preview can adopt
         * a lone, unused stub. Loaded assets require a unique path match when terrains exist.
         * Further updates only touch that binding and stop after any document or world change.
         */
        void SyncToEngine();

      private:
        // UI rendering (TerrainEditorUI.cpp)
        void RenderNoTerrainView();
        void RenderToolPalette();
        void RenderBrushSettings();
        void RenderHeightmapTools();
        void RenderTexturePaintingTools();
        void RenderDetailPlacementTools();
        void RenderTerrainProperties();
        void RenderTextureLayersPanel();
        void RenderDetailMeshesPanel();
        void RenderGenerationTools();

        /// @brief Re-seed the Save/Load path buffers from the terrain that is now current.
        /// Called whenever the current terrain changes, so the Save field can never keep pointing at
        /// the previous terrain's file.
        void RefreshPathBuffers();

        // Tool application (TerrainEditorTools.cpp)
        void ApplySculptingTool(const XMFLOAT3& worldPosition, float strength);
        void ApplyTexturePaintingTool(const XMFLOAT3& worldPosition, float strength);
        void ApplyDetailPlacementTool(const XMFLOAT3& worldPosition, float strength);
        void ModifyTerrainHeight(int centerX, int centerY, float radius, float heightDelta);
        void PaintLayer(int layerIndex, const XMFLOAT3* center, float strength);
        bool ExchangePaint(TerrainOperation& operation);
        void ClearPaintHistory();
        float CalculateTerrainSlope(int x, int y) const;
        bool WorldToHeightmapCoords(const XMFLOAT3& worldPosition, int& outX, int& outY) const;
        bool WorldToSplatmapCoords(const XMFLOAT3& worldPosition, int& outX, int& outY) const;
        float GeneratePerlinNoise(float x, float y, float frequency) const;
        void ApplyHydraulicErosion(int x, int y, float strength);

      private:
        EditorDocument* m_document = nullptr;
        std::shared_ptr<const TerrainRuntimeBinding> m_runtimeBinding;
        bool m_acquireBinding = false;
        std::unique_ptr<TerrainData> m_currentTerrain;
        std::string m_terrainFilePath;
        TerrainTool m_currentTool = TerrainTool::SCULPT_RAISE;
        TerrainBrush m_brushSettings;
        int m_selectedTextureLayer = 0;
        float m_stampOffset[2] = {};
        std::string m_paintMessage;
        int m_selectedDetailMesh = 0;

        bool m_isApplyingTool = false;
        XMFLOAT3 m_lastToolPosition = {0, 0, 0};
        float m_lastToolTime = 0.0f;

        std::vector<std::unique_ptr<TerrainOperation>> m_undoStack;
        std::vector<std::unique_ptr<TerrainOperation>> m_redoStack;
        int m_maxUndoOperations = 50;
        std::unique_ptr<TerrainOperation> m_currentOperation;

        bool m_showHeightmapTools = true;
        bool m_showTexturePainting = false;
        bool m_showDetailPlacement = false;
        bool m_showGenerationTools = false;
        float m_toolPanelWidth = 250.0f;

        // UI path buffers. These were function-local statics inside the render functions: process-wide
        // mutable state shared by every TerrainEditor instance and seeded exactly once, so after loading a
        // second terrain the Save field still named the first one and Save silently overwrote it.
        char m_savePathBuffer[256] = {};
        char m_loadPathBuffer[256] = {};
        /// Last save/load/layer failure, shown inline so a refused operation is visible in the UI.
        std::string m_terrainIoMessage;

        bool m_showWireframe = false;
        bool m_showNormals = false;
        bool m_showSplatmaps = false;
        bool m_showBrushPreview = true;

        int m_meshLODLevels = 4;
        float m_cullDistance = 1000.0f;
        bool m_enableOcclusionCulling = true;

        // CPU-side mesh data rebuilt by UpdateTerrainMesh()
        std::vector<XMFLOAT3> m_meshVertices;
        std::vector<XMFLOAT3> m_meshNormals;
        std::vector<uint32_t> m_meshIndices;
        bool m_meshDirty = false;

        // Collision heightfield rebuilt by UpdateTerrainCollision()
        std::vector<float> m_collisionHeights;
        bool m_collisionDirty = false;

        struct GenerationParams
        {
            int noiseOctaves = 6;
            float noiseFrequency = 0.01f;
            float noiseAmplitude = 50.0f;
            float noiseLacunarity = 2.0f;
            float noisePersistence = 0.5f;
            int erosionIterations = 100;
            float erosionStrength = 0.1f;
            float evaporationRate = 0.02f;
            float depositionRate = 0.3f;
            int smoothIterations = 1;
            float smoothStrength = 0.5f;
        } m_generationParams;
    };

} // namespace SparkEditor
