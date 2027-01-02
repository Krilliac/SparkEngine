/**
 * @file MaterialEditorPanel.h
 * @brief Visual material and shader property editor
 * @author Spark Engine Team
 * @date 2025
 *
 * Provides a node-graph-style material editor for creating and editing PBR
 * materials. Supports editing shader parameters, texture slot assignment,
 * render-state configuration, and a CPU preview with selectable lighting.
 */

#pragma once

#include "../Core/EditorPanel.h"
#include "MaterialPreviewTypes.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace SparkEditor
{
    enum class MaterialTextureHealth : std::uint8_t;

    // ========================================================================
    // Material Data Structures
    // ========================================================================

    /// @brief Shader parameter types supported in the material editor.
    enum class ShaderParamType
    {
        Float,
        Float2,
        Float3,
        Float4,
        Int,
        Bool,
        Texture2D,
        TextureCube,
        Color,
        Matrix4x4
    };

    /// @brief A single editable shader parameter.
    struct ShaderParameter
    {
        std::string name;                              ///< HLSL/GLSL parameter name.
        std::string displayName;                       ///< Human-readable label for the UI.
        ShaderParamType type = ShaderParamType::Float; ///< Data type.
        std::string group;                             ///< UI grouping (e.g., "Surface", "Normal", "Emission").

        // Values stored as floats for numeric types
        float floatValues[16] = {}; ///< Numeric value storage (float, vec, matrix).
        int intValue = 0;           ///< Integer parameter value.
        bool boolValue = false;     ///< Boolean toggle value.
        std::string texturePath;    ///< Path to assigned texture (for Texture types).

        // UI hints
        float minValue = 0.0f; ///< Minimum slider value.
        float maxValue = 1.0f; ///< Maximum slider value.
        float step = 0.01f;    ///< Slider step increment.
        std::string tooltip;   ///< Tooltip text shown on hover.
        bool isHDR = false;    ///< True for HDR color parameters (unclamped range).
    };

    /// @brief Texture slot in a material.
    struct TextureSlot
    {
        std::string name;        ///< Slot name (e.g., "Albedo", "Normal", "Roughness")
        std::string texturePath; ///< Path to the assigned texture asset.
        int bindSlot = 0;        ///< Shader texture register slot (t0, t1, ...).
        bool isAssigned = false; ///< Whether a texture is currently bound.

        // Sampling options
        enum class FilterMode
        {
            Point,
            Bilinear,
            Trilinear,
            Anisotropic
        };
        FilterMode filter = FilterMode::Trilinear;

        enum class WrapMode
        {
            Repeat,
            Clamp,
            Mirror,
            Border
        };
        WrapMode wrapU = WrapMode::Repeat;
        WrapMode wrapV = WrapMode::Repeat;

        float tilingU = 1.0f; ///< Horizontal texture tiling.
        float tilingV = 1.0f; ///< Vertical texture tiling.
        float offsetU = 0.0f; ///< Horizontal texture offset.
        float offsetV = 0.0f; ///< Vertical texture offset.
    };

    /// @brief Render state configuration for a material.
    struct MaterialRenderState
    {
        enum class BlendMode
        {
            Opaque,
            AlphaBlend,
            Additive,
            Multiply,
            Custom
        };
        BlendMode blendMode = BlendMode::Opaque;

        enum class CullMode
        {
            Back,
            Front,
            None
        };
        CullMode cullMode = CullMode::Back;

        bool depthWrite = true;          ///< Write to the depth buffer.
        bool depthTest = true;           ///< Test against the depth buffer.
        bool castShadows = true;         ///< Whether this material casts shadows.
        bool receiveShadows = true;      ///< Whether this material receives shadows.
        float alphaClipThreshold = 0.5f; ///< Alpha value below which pixels are discarded.
        int renderQueue = 2000;          ///< Sorting order
    };

    /// @brief Complete material definition.
    struct MaterialDefinition
    {
        std::string name;
        std::string shaderPath;
        std::string filePath; ///< Asset path on disk

        std::vector<ShaderParameter> parameters;
        std::vector<TextureSlot> textureSlots;
        MaterialRenderState renderState;

        std::filesystem::file_time_type diskStamp{};
        std::uint64_t diskFingerprint = 0;
        bool isModified = false;
        bool isBuiltIn = false;          ///< Engine default material (read-only)
        bool pendingFirstSave = false;   ///< Newly authored files must never replace another author's file.
        std::string projectAssetsRoot{}; ///< Editor-only ownership, empty for standalone materials.

        /// @brief Find a parameter by name.
        ShaderParameter* FindParameter(const std::string& paramName)
        {
            for (auto& p : parameters)
            {
                if (p.name == paramName)
                {
                    return &p;
                }
            }
            return nullptr;
        }

        /// @brief Find a texture slot by name.
        TextureSlot* FindTextureSlot(const std::string& slotName)
        {
            for (auto& s : textureSlots)
            {
                if (s.name == slotName)
                {
                    return &s;
                }
            }
            return nullptr;
        }
    };

    // ========================================================================
    // Material Editor Panel
    // ========================================================================

    /**
     * @brief Visual material editor panel
     *
     * Features:
     * - Material list with search and filtering
     * - PBR property editing (albedo, metallic, roughness, normal, emission, AO)
     * - Texture slot assignment with drag-and-drop from asset browser
     * - Tiling, offset, and sampling controls per texture
     * - Render state editing (blend mode, cull mode, depth, shadows)
     * - Shader selection and parameter auto-discovery
     * - Live shaded primitive preview with selectable lighting
     * - Material comparison (side-by-side)
     * - Material instancing (create variants from a base)
     * - Undo/redo support via command pattern
     * - Save/load materials as .spkmat files
     */
    class MaterialEditorPanel : public EditorPanel
    {
      public:
        MaterialEditorPanel();
        ~MaterialEditorPanel() override = default;

        bool Initialize() override;
        void Update(float deltaTime) override;
        void Render() override;
        void Shutdown() override;
        bool HandleEvent(const std::string& eventType, void* eventData) override;

        /// Clear drafts only on a successful project transition, never on a texture-root refresh.
        void ResetForProject(const std::string& assets);

        /// Project-relative textures and new material files resolve against this project's Assets directory.
        void SetTextureRoot(const std::string& assets)
        {
            m_textureRoot = assets;
            m_previewAlbedo = {};
            m_textureHealth.clear();
            m_materialError.clear();
        }

        /// @brief Open a material for editing by path.
        void OpenMaterial(const std::string& materialPath);

        /// @brief Start a named draft, leaving the current selection intact on invalid input.
        bool CreateMaterial(const std::string& name, const std::string& shaderPath);

        /// @brief Save the current material.
        bool SaveMaterial();
        bool RefreshSelectedMaterial();

        /// @brief Shared availability for the toolbar and focused save shortcut.
        [[nodiscard]] bool CanSaveSelection() const;

        /// @brief Check if the material has unsaved changes.
        bool HasUnsavedChanges() const;

      private:
        void RenderMaterialList();
        bool AddDraft(MaterialDefinition material);
        void RemoveMaterial(int index);
        void RenderShaderSelector();
        void RenderParameterEditor();
        void RenderParameterGroup(const std::string& groupName, std::vector<ShaderParameter*>& params);
        void RenderFloatParam(ShaderParameter& param);
        void RenderVectorParam(ShaderParameter& param);
        void RenderColorParam(ShaderParameter& param);
        void RenderBoolParam(ShaderParameter& param);
        void RenderTextureParam(ShaderParameter& param);
        void RenderTextureSlots();
        void RenderTextureSlotEditor(TextureSlot& slot);
        void RenderRenderStateEditor();
        void RenderPreview();
        void RenderToolbar();
        void LoadDefaultMaterials();
        void PopulateDefaultPBRParameters(MaterialDefinition& material);

        // Cached on the UI thread. Editing a path probes the new value immediately.
        std::string m_textureRoot;
        std::unordered_map<std::string, MaterialTextureHealth> m_textureHealth;
        double m_nextTextureRefresh = 0;

        // Materials
        std::vector<MaterialDefinition> m_materials;
        int m_selectedMaterialIndex = -1;
        float m_reloadDelay = 0.0f;
        MaterialDefinition* GetSelectedMaterial();

        // Available shaders
        struct ShaderInfo
        {
            std::string name;
            std::string path;
            std::string description;
        };
        std::vector<ShaderInfo> m_availableShaders;

        /**
     * @brief Rebuild m_availableShaders by enumerating the shipped shader tree
     *
     * Replaces a hard-coded list of twelve filenames, of which only one existed, so the picker cannot offer
     * a shader the engine has no file for.
     */
        void PopulateAvailableShaders();

        // UI state
        char m_searchFilter[256] = "";
        char m_draftName[128] = "NewMaterial";
        int m_draftShader = 0;
        std::string m_materialError;
        bool m_showPreview = true;
        bool m_showRenderState = false;
        float m_previewYaw = 0.0f;
        MaterialPreview::Shape m_previewShape = MaterialPreview::Shape::Sphere;
        MaterialPreview::Lighting m_previewLighting = MaterialPreview::Lighting::Studio;
        MaterialPreview::Mesh m_previewMesh;
        MaterialPreview::AlbedoCache m_previewAlbedo;
        bool m_previewRotate = true;
        float m_previewRotationSpeed = 30.0f; ///< Degrees per second
    };

} // namespace SparkEditor
