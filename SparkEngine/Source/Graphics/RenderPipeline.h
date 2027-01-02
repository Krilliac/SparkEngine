/**
 * @file RenderPipeline.h
 * @brief Frame graph-based render pipeline (R3.1, R3.3 — Architecture Analysis)
 *
 * Extracted from GraphicsEngine to separate pipeline management from device
 * and scene logic. RenderPipeline owns the RenderGraph and orchestrates
 * the frame's render passes.
 *
 * @threadsafety Main thread only.
 */

#pragma once

#include <cstdint>
#include "../Core/Platform.h"
#include "RenderGraph.h"
#include "RenderDevice.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include <functional>

// Forward declarations
class GraphicsEngine;
class GameObject;
class Mesh;

namespace Spark::Graphics
{
    inline bool IsFiniteMatrix(const DirectX::XMMATRIX& matrix) noexcept
    {
        DirectX::XMFLOAT4X4 values;
        DirectX::XMStoreFloat4x4(&values, matrix);
        for (const auto& row : values.m)
        {
            for (float value : row)
            {
                if (!std::isfinite(value))
                {
                    return false;
                }
            }
        }
        return true;
    }

    inline bool IsUsableCameraMatrix(const DirectX::XMMATRIX& matrix) noexcept
    {
        if (!IsFiniteMatrix(matrix))
        {
            return false;
        }
        DirectX::XMFLOAT4X4 values;
        DirectX::XMStoreFloat4x4(&values, matrix);
        double rowNormProduct = 1.0;
        for (const auto& row : values.m)
        {
            const auto nx = static_cast<double>(row[0]);
            const auto ny = static_cast<double>(row[1]);
            const auto nz = static_cast<double>(row[2]);
            const auto nw = static_cast<double>(row[3]);
            const double rowNorm = std::sqrt(nx * nx + ny * ny + nz * nz + nw * nw);
            if (!std::isfinite(rowNorm) || rowNorm <= 1.0e-7)
            {
                return false;
            }
            rowNormProduct *= rowNorm;
        }
        if (!std::isfinite(rowNormProduct) || rowNormProduct <= 0.0)
        {
            return false;
        }
        const auto minor2x2 = [&](int r, int a, int b) -> double
        {
            return static_cast<double>(values.m[r][a]) * static_cast<double>(values.m[r + 1][b]) -
                   static_cast<double>(values.m[r][b]) * static_cast<double>(values.m[r + 1][a]);
        };
        const double det = minor2x2(0, 0, 1) * minor2x2(2, 2, 3) - minor2x2(0, 0, 2) * minor2x2(2, 1, 3) +
                           minor2x2(0, 0, 3) * minor2x2(2, 1, 2) + minor2x2(0, 1, 2) * minor2x2(2, 0, 3) -
                           minor2x2(0, 1, 3) * minor2x2(2, 0, 2) + minor2x2(0, 2, 3) * minor2x2(2, 0, 1);
        return std::isfinite(det) && std::abs(det) > 1.0e-6 * rowNormProduct;
    }

    /// Main-thread query of bounds metadata owned by the uploaded vertex buffer.
    /// Returns five units when the mesh has no uploaded bounds metadata.
    float GetUploadedMeshBoundsRadius(const Mesh& mesh);

    /**
     * @brief Render pass configuration for the render graph.
     */
    struct RenderPassConfig
    {
        std::string name;    ///< Pass name for debugging
        bool enabled = true; ///< Whether this pass executes
        int priority = 0;    ///< Execution priority (lower = earlier)
    };

    /**
     * @brief Frame graph-based render pipeline manager.
     *
     * RenderPipeline integrates the existing RenderGraph system to provide
     * a declarative, DAG-based rendering pipeline. Each render technique
     * (G-buffer, lighting, post-process, UI) is a graph node with automatic
     * resource lifetime management.
     *
     * ### RenderGraph Integration (R3.3)
     * Instead of hardcoded RenderForward()/RenderDeferred() calls, the
     * pipeline constructs a RenderGraph each frame:
     * 1. AddPass() declares resource reads/writes for each technique
     * 2. Compile() performs topological sort and dead-pass elimination
     * 3. Execute() runs passes in dependency order
     *
     * ### Pass Registration
     * @code
     *   pipeline.RegisterPass("GBuffer", PassPhase::Geometry, [](RenderGraph& graph) {
     *       graph.AddPass("GBuffer", RenderGraphPassType::Graphics, [](RenderGraphBuilder&) {},
     *                     [](const RenderGraphResourceRegistry&) { DrawGeometry(); });
     *   });
     * @endcode
     */
    class RenderPipeline
    {
      public:
        /**
         * @brief Render pipeline phases (execution order).
         */
        enum class PassPhase
        {
            Shadow,      ///< Shadow map generation
            Geometry,    ///< G-buffer fill / forward geometry
            Lighting,    ///< Deferred lighting resolve
            Transparent, ///< Transparent / alpha-blended objects
            PostProcess, ///< HDR tonemapping, bloom, SSAO, etc.
            UI,          ///< ImGui / HUD overlay
            Debug,       ///< Debug visualization

            Count
        };

        enum class ExecutionMode : int
        {
            Sequential,
            RenderGraphBased
        };

        void SetExecutionMode(ExecutionMode mode)
        {
            if (mode == ExecutionMode::Sequential || mode == ExecutionMode::RenderGraphBased)
            {
                m_executionMode = mode;
            }
        }
        ExecutionMode GetExecutionMode() const { return m_executionMode; }

        RenderPipeline() = default;
        ~RenderPipeline() = default;

        /**
         * @brief Initialize the pipeline with a render device.
         * @param device  Non-owning pointer to the RenderDevice.
         * @return true on success.
         */
        bool Initialize(RenderDevice* device);

        /// Device-free graph for CPU passes. Uses the same ordering and execution as device-backed frames.
        bool InitializeForAnalysis()
        {
            if (m_executing)
            {
                return false;
            }
            Shutdown();
            m_renderGraph = std::make_unique<RenderGraph>("MainPipeline");
            return true;
        }

        /// Change graph descriptors only. The device owns the swap chain and actual viewport.
        bool Resize(double width, double height)
        {
            const auto valid = [](double value)
            { return value >= 1.0 && value <= 16384.0 && value == std::floor(value); };
            if (!m_renderGraph || m_executing || !valid(width) || !valid(height))
            {
                return false;
            }
            m_width = static_cast<uint32_t>(width);
            m_height = static_cast<uint32_t>(height);
            return true;
        }

        uint32_t GetWidth() const { return m_width; }
        uint32_t GetHeight() const { return m_height; }

        static bool IsValidProjection(const DirectX::XMMATRIX& projection)
        {
            if (!IsUsableCameraMatrix(projection))
            {
                return false;
            }
            DirectX::XMFLOAT4X4 p;
            DirectX::XMStoreFloat4x4(&p, projection);
            // Only decode standard row-vector D3D perspective matrices. Orthographic and custom
            // projections do not encode a perspective field of view.
            if (p.m[3][3] != 0.0f || std::abs(p.m[2][3]) != 1.0f)
            {
                return true;
            }
            const double x = p.m[0][0];
            const double y = p.m[1][1];
            const double depth = static_cast<double>(p.m[2][2]) * p.m[2][3];
            if (x <= 0.0 || y < 1.0e-4 || y > 1.0e4 || depth <= 1.0)
            {
                return false;
            }
            const double aspect = y / x;
            const double nearPlane = -p.m[3][2] / depth;
            const double farPlane = -p.m[3][2] / (depth - 1.0);
            return aspect >= 1.0 / 128.0 && aspect <= 128.0 && nearPlane > 0.0 && nearPlane < farPlane &&
                   farPlane <= std::numeric_limits<float>::max();
        }

        static DirectX::XMFLOAT3 NormalizeLightDirection(const DirectX::XMFLOAT3& v)
        {
            const double length = std::hypot(static_cast<double>(v.x), v.y, v.z);
            if (!std::isfinite(length) || length == 0.0)
            {
                return {0.0f, -1.0f, 0.0f};
            }
            return {static_cast<float>(v.x / length), static_cast<float>(v.y / length),
                    static_cast<float>(v.z / length)};
        }

        static float LightIntensity(float value) { return std::isfinite(value) && value > 0.0f ? value : 0.0f; }
        static float LightRange(float value) { return std::isfinite(value) && value > 0.0f ? value : 1.0f; }

        /// Main-thread initialization borrowing an existing engine and its device.
        bool InitializeForGraphicsEngine(GraphicsEngine* engine);

        /**
         * @brief Set the graphics engine for pass delegation.
         *
         * Passes delegate rendering work to GraphicsEngine methods
         * (ProcessDrawList, FillGBuffer, LightingPass, etc.) rather
         * than reimplementing rendering logic.
         *
         * @param engine  Non-owning pointer to the GraphicsEngine.
         */
        void SetGraphicsEngine(GraphicsEngine* engine)
        {
            if (!m_executing)
            {
                m_graphicsEngine = engine;
            }
        }

        /**
         * @brief Shut down and release all pipeline resources.
         */
        void Shutdown();

        /**
         * @brief Build and execute the frame's render graph.
         *
         * Constructs the graph from registered passes, compiles it (sorts,
         * culls dead passes, allocates transient resources), and executes
         * all passes in dependency order.
         *
         * @param viewMatrix  Camera view matrix.
         * @param projMatrix  Camera projection matrix.
         * @param cameraPos   Camera world-space position.
         * @param visibleObjects Borrowed scene objects for the synchronous geometry pass.
         */
        void ExecuteFrame(const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projMatrix,
                          const DirectX::XMFLOAT3& cameraPos, const std::vector<GameObject*>& visibleObjects = {});

        /**
         * @brief Register a custom render pass.
         *
         * @param name     Unique pass name.
         * @param phase    Execution phase determining pass order.
         * @param setupFn  Setup function called during graph construction.
         * @param priority Lower values run first within a phase. Ties retain registration order.
         */
        using PassSetupFn = std::function<void(RenderGraph&)>;
        void RegisterPass(const std::string& name, PassPhase phase, PassSetupFn setupFn, int priority = 0);

        /**
         * @brief Remove a registered pass by name.
         */
        void RemovePass(const std::string& name);

        /**
         * @brief Enable or disable a pass by name.
         */
        void SetPassEnabled(const std::string& name, bool enabled);

        /**
         * @brief Get the underlying render graph for diagnostics.
         */
        const RenderGraph* GetRenderGraph() const { return m_renderGraph.get(); }

        /**
         * @brief Get pipeline statistics from the last frame.
         */
        std::string Console_GetPipelineStats() const;

      private:
        struct RegisteredPass
        {
            std::string name;
            PassPhase phase;
            PassSetupFn setupFn;
            int priority = 0;
            bool enabled = true;
        };

        void BuildDefaultPasses(bool forwardGeometry = false);
        bool PrepareGraphicsFrame();
        bool m_executing = false;
        uint32_t m_width = 1920;
        uint32_t m_height = 1080;

        RenderDevice* m_device = nullptr;
        GraphicsEngine* m_graphicsEngine = nullptr; ///< Non-owning; for pass delegation
        std::unique_ptr<RenderGraph> m_renderGraph;
        std::vector<RegisteredPass> m_passes;
        ExecutionMode m_executionMode = ExecutionMode::RenderGraphBased;
        bool m_passesDirty = true;

        std::vector<GameObject*> m_frameObjects; ///< Borrowed only for synchronous graph execution.

        /// Per-frame camera state, stored by ExecuteFrame for use by pass lambdas.
        DirectX::XMMATRIX m_frameView = DirectX::XMMatrixIdentity();
        DirectX::XMMATRIX m_frameProj = DirectX::XMMatrixIdentity();
        DirectX::XMFLOAT3 m_frameCameraPos = {0.0f, 0.0f, 0.0f};
    };

    inline void RenderPipeline::Shutdown()
    {
        if (m_executing)
        {
            return;
        }
        m_frameObjects.clear();
        m_passesDirty = true;
        m_width = 1920;
        m_height = 1080;
        m_passes.clear();
        m_renderGraph.reset();
        m_device = nullptr;
        m_graphicsEngine = nullptr;
    }

    /// Executes a single frame: re-sorts passes if dirty, builds the render graph
    /// from enabled passes, compiles it (dependency sort + dead-pass culling), then executes.
    inline void RenderPipeline::ExecuteFrame(const DirectX::XMMATRIX& viewMatrix, const DirectX::XMMATRIX& projMatrix,
                                             const DirectX::XMFLOAT3& cameraPos,
                                             const std::vector<GameObject*>& visibleObjects)
    {
        if (!m_renderGraph || m_executing)
        {
            return;
        }

        m_renderGraph->Clear();
        m_renderGraph->GetBlackboard().Clear();
        if (!IsUsableCameraMatrix(viewMatrix) || !IsValidProjection(projMatrix) ||
            !IsFiniteMatrix(viewMatrix * projMatrix) || !std::isfinite(cameraPos.x) || !std::isfinite(cameraPos.y) ||
            !std::isfinite(cameraPos.z))
        {
            return;
        }
#ifdef SPARK_PLATFORM_WINDOWS
        if (m_graphicsEngine && !PrepareGraphicsFrame())
        {
            return;
        }
#endif
        // A callback must not destroy the active graph or invalidate the setup loop.
        struct FrameScope
        {
            RenderPipeline& pipeline;
            ~FrameScope()
            {
                pipeline.m_frameObjects.clear();
                pipeline.m_executing = false;
            }
        } scope{*this};
        m_executing = true;
        const ExecutionMode mode = m_executionMode;
        // Store per-frame camera state for pass lambdas
        m_frameView = viewMatrix;
        m_frameProj = projMatrix;
        m_frameCameraPos = cameraPos;

        // Sort passes if registrations changed
        if (m_passesDirty)
        {
            std::stable_sort(m_passes.begin(), m_passes.end(), [](const RegisteredPass& a, const RegisteredPass& b)
                             { return a.phase == b.phase ? a.priority < b.priority : a.phase < b.phase; });
            m_passesDirty = false;
        }

        for (const auto& pass : m_passes)
        {
            if (pass.enabled && pass.setupFn)
            {
                pass.setupFn(*m_renderGraph);
            }
        }

        const auto& nodes = m_renderGraph->GetPasses();
        if (mode == ExecutionMode::RenderGraphBased)
        {
            // All registered callbacks can modify the external scene target, including
            // overlays with no declared outputs. Version a virtual import to serialize
            // those writes without allocating an extra texture or assuming a final phase.
            if (!nodes.empty())
            {
                auto frame = m_renderGraph->Import("PipelineFrame", nullptr);
                for (const auto& node : nodes)
                {
                    RenderGraphBuilder builder(*m_renderGraph, *node);
                    builder.Read(frame);
                    frame = builder.Write(frame);
                }
            }
            m_renderGraph->Compile();
        }

        m_frameObjects.assign(visibleObjects.begin(), visibleObjects.end());
        if (mode == ExecutionMode::Sequential)
        {
            // This pipeline uses an analysis-only graph. GraphicsEngine owns the targets.
            const RenderGraphResourceRegistry registry(m_renderGraph->GetResources());
            for (const auto& node : nodes)
            {
                node->Execute(registry);
            }
        }
        else
        {
            m_renderGraph->Execute();
        }
    }

    /// Registers a named render pass at a given phase. Replaces any existing pass with the same name.
    /// Marks the pass list dirty so it will be re-sorted before the next frame execution.
    inline void RenderPipeline::RegisterPass(const std::string& name, PassPhase phase, PassSetupFn setupFn,
                                             int priority)
    {
        if (m_executing || name.empty() || phase < PassPhase::Shadow || phase >= PassPhase::Count)
        {
            return;
        }
        // Remove existing pass with same name
        RemovePass(name);

        RegisteredPass pass;
        pass.name = name;
        pass.phase = phase;
        pass.setupFn = std::move(setupFn);
        pass.priority = priority;
        pass.enabled = true;

        m_passes.push_back(std::move(pass));
        m_passesDirty = true;
    }

    inline void RenderPipeline::RemovePass(const std::string& name)
    {
        if (m_executing)
        {
            return;
        }
        auto it = std::remove_if(m_passes.begin(), m_passes.end(),
                                 [&name](const RegisteredPass& p) { return p.name == name; });
        if (it != m_passes.end())
        {
            m_passes.erase(it, m_passes.end());
            m_passesDirty = true;
        }
    }

    inline void RenderPipeline::SetPassEnabled(const std::string& name, bool enabled)
    {
        for (auto& pass : m_passes)
        {
            if (pass.name == name)
            {
                pass.enabled = enabled;
                return;
            }
        }
    }

} // namespace Spark::Graphics
