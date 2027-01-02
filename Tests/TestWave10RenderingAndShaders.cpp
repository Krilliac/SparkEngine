// Regression tests exercise the production compilers, CPU paths and resource lifecycle guards.
#include "TestFramework.h"

#include "Graphics/AdaptiveProbeVolumes.h"
#include "Graphics/AsyncComputeScheduler.h"
#include "Graphics/BloomEffect.h"
#include "Graphics/ClipmapTerrain.h"
#include "Graphics/ClusteredLightGPU.h"
#include "Graphics/HybridRT/ProbeSystem.h"
#include "Graphics/HybridRT/RTCompositor.h"
#include "Graphics/HybridRT/SDFSceneManager.h"
#include "Graphics/Neural/CpuNeuralInference.h"
#include "Graphics/Neural/CpuNeuralTraining.h"
#include "Graphics/Neural/NeuralInference.h"
#include "Graphics/Neural/NeuralRadianceCache.h"
#include "Graphics/Neural/NeuralTextureCompressor.h"
#include "Graphics/Neural/NeuralWeights.h"
#include "Graphics/ShaderGraph/ShaderGraphCompiler.h"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace Spark::Graphics;
using namespace Spark::Graphics::Neural;

namespace
{
    constexpr float kBadFloat = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInfinity = std::numeric_limits<float>::infinity();
    constexpr float kLargest = std::numeric_limits<float>::max();

    // Public decompression fixes the final activation to sigmoid, hiding raw infinities.
    // Explicit instantiation permits naming a private member without changing production access.
    struct DecodeBlockMember
    {
        using Type = std::vector<uint8_t> (NeuralTextureCompressor::*)(const std::vector<float>&, const NetworkDesc&,
                                                                       uint32_t, uint32_t);
        friend Type GetDecodeBlock(DecodeBlockMember);
    };

    template <DecodeBlockMember::Type Member> struct DecodeBlockAccess
    {
        friend DecodeBlockMember::Type GetDecodeBlock(DecodeBlockMember) { return Member; }
    };

    template struct DecodeBlockAccess<&NeuralTextureCompressor::DecodeBlockCPU>;

    ShaderNode GraphNode(uint32_t id, ShaderNodeType type)
    {
        ShaderNode node;
        node.id = id;
        node.type = type;
        return node;
    }

    ShaderGraphInput SurfaceGraph()
    {
        ShaderGraphInput graph;
        graph.nodes = {GraphNode(1, ShaderNodeType::ConstantFloat), GraphNode(2, ShaderNodeType::Add),
                       GraphNode(3, ShaderNodeType::SurfaceOutput)};
        graph.nodes.front().inputs.push_back({{0.25f}});
        graph.connections = {{1, 0, 2, 0}, {2, 0, 3, 0}, {1, 0, 3, 2}};
        graph.surfaceOutputNodeID = 3;
        return graph;
    }

    void RejectGraph(const ShaderGraphInput& graph)
    {
        const auto result = ShaderGraphCompiler::Compile(graph);
        EXPECT_FALSE(result.success);
        EXPECT_FALSE(result.errors.empty());
        EXPECT_TRUE(result.vertexShader.empty());
        EXPECT_TRUE(result.pixelShader.empty());
    }

    TrainedNetwork LinearModel()
    {
        TrainedNetwork model;
        model.desc.layers.push_back({1, 1, ActivationType::None});
        model.weights = {0.5f, 0.125f};
        return model;
    }

    struct WeightFile
    {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("wave10-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".nnw");

        ~WeightFile()
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }

        template <typename T> void Overwrite(std::streamoff offset, T value) const
        {
            std::fstream stream(path, std::ios::in | std::ios::out | std::ios::binary);
            stream.seekp(offset);
            stream.write(reinterpret_cast<const char*>(&value), sizeof(value));
            stream.close();
            EXPECT_TRUE(stream.good());
        }
    };

    DirectX::XMFLOAT4X4 IdentityTransform()
    {
        DirectX::XMFLOAT4X4 matrix{};
        for (int axis = 0; axis < 4; ++axis)
        {
            matrix.m[axis][axis] = 1.0f;
        }
        return matrix;
    }

    // Singleton services must not leak queued work or cached terrain between cases.
    template <typename Service> struct ScopedService
    {
        Service& instance = Service::GetInstance();
        ScopedService() { instance.Shutdown(); }
        ~ScopedService() { instance.Shutdown(); }
    };
} // namespace

TEST(Wave10RenderingShaders_SurfaceProducesTypedGGX)
{
    const auto output = ShaderGraphCompiler::Compile(SurfaceGraph());
    ASSERT_TRUE(output.success);
    EXPECT_TRUE(output.vertexShader.find("SV_POSITION") != std::string::npos);
    EXPECT_TRUE(output.pixelShader.find("float3 baseColor = (node2_out0).xyz") != std::string::npos);
    EXPECT_TRUE(output.pixelShader.find("denominator * denominator, 1e-4f") != std::string::npos);
    EXPECT_TRUE(output.pixelShader.find("pow(1.0 - saturate(dot(H, V))") != std::string::npos);
    EXPECT_TRUE(output.pixelShader.find("float3 N = normalize(input.Normal)") != std::string::npos);
}

TEST(Wave10RenderingShaders_UnlitSplitAlphaAndTexture)
{
    ShaderGraphInput graph;
    graph.unlitOutputNodeID = 4;
    graph.nodes = {GraphNode(1, ShaderNodeType::UVCoords), GraphNode(2, ShaderNodeType::TextureSample),
                   GraphNode(3, ShaderNodeType::SplitVector), GraphNode(4, ShaderNodeType::UnlitOutput)};
    graph.connections = {{1, 0, 2, 0}, {2, 0, 3, 0}, {2, 0, 4, 0}, {3, 3, 4, 1}};
    const auto output = ShaderGraphCompiler::Compile(graph);
    ASSERT_TRUE(output.success);
    EXPECT_EQ(output.textureSlotCount, 1);
    EXPECT_TRUE(output.pixelShader.find("tex0.Sample(linearSampler, node1_out0)") != std::string::npos);
    EXPECT_TRUE(output.pixelShader.find("float node3_out3 = node2_out0.w") != std::string::npos);
    EXPECT_TRUE(output.pixelShader.find("return float4((node2_out0).xyz, node3_out3)") != std::string::npos);
    graph.connections.back().fromSocketIndex = 4;
    RejectGraph(graph);
}

TEST(Wave10RenderingShaders_SelfLoop)
{
    auto graph = SurfaceGraph();
    graph.connections.push_back({2, 0, 2, 1});
    RejectGraph(graph);
}

TEST(Wave10RenderingShaders_CycleAcrossTwoNodes)
{
    auto graph = SurfaceGraph();
    graph.nodes.push_back(GraphNode(4, ShaderNodeType::Multiply));
    graph.connections.push_back({4, 0, 2, 1});
    graph.connections.push_back({2, 0, 4, 0});
    RejectGraph(graph);
    const auto a = ShaderGraphCompiler::Compile(graph);
    const auto b = ShaderGraphCompiler::Compile(graph);
    EXPECT_TRUE(a.errors == b.errors);
    EXPECT_TRUE(a.errors.front().find("Cycle") != std::string::npos);
}

TEST(Wave10RenderingShaders_DisconnectedCycle)
{
    auto graph = SurfaceGraph();
    graph.nodes.push_back(GraphNode(4, ShaderNodeType::Sin));
    graph.connections.push_back({4, 0, 4, 0});
    RejectGraph(graph);
}

TEST(Wave10RenderingShaders_DuplicateIDAndInput)
{
    auto graph = SurfaceGraph();
    graph.nodes.push_back(GraphNode(1, ShaderNodeType::Time));
    RejectGraph(graph);
    graph.nodes.pop_back();
    graph.connections.push_back({1, 0, 3, 0});
    RejectGraph(graph);
}

TEST(Wave10RenderingShaders_MissingEndpointOrLink)
{
    auto graph = SurfaceGraph();
    graph.connections.front().fromNodeID = 99;
    RejectGraph(graph);
    graph.connections.front() = {1, 0, 99, 0};
    RejectGraph(graph);
    graph = SurfaceGraph();
    graph.nodes[1].inputs.resize(2);
    graph.nodes[1].inputs[1].isConnected = true;
    RejectGraph(graph);
}

TEST(Wave10RenderingShaders_PinRangesAndOutputType)
{
    auto graph = SurfaceGraph();
    graph.connections.front().fromSocketIndex = 1;
    RejectGraph(graph);
    graph.connections.front() = {1, 0, 2, 2};
    RejectGraph(graph);
    graph.connections.front() = {1, 0, 3, UINT32_MAX};
    RejectGraph(graph);
    graph = SurfaceGraph();
    graph.surfaceOutputNodeID = 2;
    RejectGraph(graph);
    graph = SurfaceGraph();
    graph.nodes[0].type = static_cast<ShaderNodeType>(999);
    RejectGraph(graph);
}

TEST(Wave10RenderingShaders_InvalidFloatComponents)
{
    auto graph = SurfaceGraph();
    graph.nodes.front().type = ShaderNodeType::ConstantVec4;
    for (float invalid : {kBadFloat, kInfinity, -kInfinity})
    {
        graph.nodes.front().inputs[0].defaultValue[3] = invalid;
        RejectGraph(graph);
    }
}

TEST(Wave10RenderingShaders_DepthLimitAndSharedSubgraph)
{
    ShaderGraphInput graph;
    constexpr uint32_t limit = static_cast<uint32_t>(ShaderGraphCompiler::MaxDepth);
    graph.nodes.push_back(GraphNode(1, ShaderNodeType::Time));
    for (uint32_t id = 2; id < limit; ++id)
    {
        graph.nodes.push_back(GraphNode(id, ShaderNodeType::Sin));
        graph.connections.push_back({id - 1, 0, id, 0});
    }
    graph.nodes.push_back(GraphNode(limit, ShaderNodeType::SurfaceOutput));
    graph.surfaceOutputNodeID = limit;
    graph.connections.push_back({limit - 1, 0, limit, 0});
    EXPECT_TRUE(ShaderGraphCompiler::Compile(graph).success);
    // DFS first reaches the long chain by the shorter path. Reusing it adds one more level.
    graph.nodes.push_back(GraphNode(limit + 1, ShaderNodeType::Cos));
    graph.connections.push_back({limit - 1, 0, limit + 1, 0});
    graph.connections.push_back({limit + 1, 0, limit, 1});
    RejectGraph(graph);
}

TEST(Wave10RenderingShaders_NodeLimit)
{
    auto graph = SurfaceGraph();
    for (uint32_t i = 4; i <= ShaderGraphCompiler::MaxNodes + 1; ++i)
    {
        graph.nodes.push_back(GraphNode(i, ShaderNodeType::Time));
    }
    RejectGraph(graph);
}

TEST(Wave10RenderingShaders_SDFPrimitiveDimensions)
{
    SDFPrimitive primitive;
    EXPECT_TRUE(IsValidSDFPrimitive(primitive));
    primitive.radius = 0.0f;
    EXPECT_FALSE(IsValidSDFPrimitive(primitive));
    primitive.type = static_cast<uint32_t>(SDFPrimitiveType::Box);
    EXPECT_TRUE(IsValidSDFPrimitive(primitive));
    primitive.halfExtents.z = 0.0f;
    EXPECT_FALSE(IsValidSDFPrimitive(primitive));
    primitive.type = static_cast<uint32_t>(SDFPrimitiveType::Capsule);
    primitive.halfExtents.y = -1.0f;
    primitive.radius = 1.0f;
    EXPECT_FALSE(IsValidSDFPrimitive(primitive));
}

TEST(Wave10RenderingShaders_SDFNonFiniteAndUnknown)
{
    SDFPrimitive primitive;
    primitive.center.y = kInfinity;
    EXPECT_FALSE(IsValidSDFPrimitive(primitive));
    primitive.center.y = 0;
    primitive.roughness = kBadFloat;
    EXPECT_FALSE(IsValidSDFPrimitive(primitive));
    primitive.roughness = 0;
    primitive.type = UINT32_MAX;
    EXPECT_FALSE(IsValidSDFPrimitive(primitive));
}

TEST(Wave10RenderingShaders_SDFShutdownRejectsUploads)
{
    SDFSceneManager scene;
    EXPECT_FALSE(scene.Initialize(nullptr, 16, 16));
    scene.Shutdown();
    scene.UpdateScene(std::vector<SDFPrimitive>(scene.GetMaxPrimitives() + 1));
    EXPECT_EQ(scene.GetPrimitiveCount(), 0u);
    EXPECT_TRUE(scene.GetPrimitiveBuffer() == nullptr);
    EXPECT_FALSE(scene.TraceGI(nullptr, {}, nullptr, nullptr, nullptr, nullptr));
}

TEST(Wave10RenderingShaders_ProbeCapacityAndOverflow)
{
    ProbeGridConfig grid;
    grid.dimensionsX = static_cast<int32_t>(ProbeSystem::kMaxProbes);
    grid.dimensionsY = grid.dimensionsZ = 1;
    EXPECT_TRUE(ProbeSystem::IsValidConfig(grid));
    grid.dimensionsZ = 2;
    EXPECT_FALSE(ProbeSystem::IsValidConfig(grid));
    grid.dimensionsX = grid.dimensionsY = grid.dimensionsZ = INT32_MAX;
    EXPECT_FALSE(ProbeSystem::IsValidConfig(grid));
    grid = {};
    grid.spacing = kLargest;
    EXPECT_FALSE(ProbeSystem::IsValidConfig(grid));
}

TEST(Wave10RenderingShaders_ProbeSpacingAndCamera)
{
    ProbeGridConfig grid;
    for (float invalid : {0.0f, -1.0f, kBadFloat, kInfinity})
    {
        grid.spacing = invalid;
        EXPECT_FALSE(ProbeSystem::IsValidConfig(grid));
    }
    ProbeSystem probes;
    const auto origin = probes.GetConfig().origin;
    probes.UpdateGridOrigin({5.0f, kInfinity, 1.0f});
    EXPECT_EQ(probes.GetConfig().origin.x, origin.x);
    EXPECT_EQ(probes.GetConfig().origin.y, origin.y);
    probes.Shutdown();
    probes.Shutdown();
    EXPECT_EQ(probes.GetProbeCount(), 0u);
}

TEST(Wave10RenderingShaders_CompositorSuspendedResize)
{
    RTCompositor compositor;
    EXPECT_FALSE(compositor.Initialize(nullptr, 0, 0));
    compositor.Resize(64, 32);
    EXPECT_TRUE(compositor.HasRenderExtent());
    compositor.Resize(0, 0);
    EXPECT_FALSE(compositor.HasRenderExtent());
    EXPECT_FALSE(compositor.IsReady());
    compositor.Resize(1, 1);
    EXPECT_TRUE(compositor.HasRenderExtent());
    compositor.Shutdown();
    compositor.Shutdown();
    EXPECT_FALSE(compositor.HasRenderExtent());
    EXPECT_FALSE(compositor.IsReady());
}

TEST(Wave10RenderingShaders_ParameterCountOverflow)
{
    NetworkDesc desc;
    desc.layers.push_back({UINT32_MAX, UINT32_MAX, ActivationType::None});
    EXPECT_EQ(desc.GetTotalParameters(), 0u);
    EXPECT_EQ(desc.GetWeightDataSize(), size_t{0});
    Trainer trainer;
    trainer.Initialize(desc);
    EXPECT_TRUE(trainer.GetGradients().empty());
    const float dummy = 0;
    EXPECT_TRUE(CpuNeuralInference::PrepareWeights(desc, &dummy).data.empty());
}

TEST(Wave10RenderingShaders_DisconnectedLayers)
{
    auto model = LinearModel();
    model.desc.layers.push_back({2, 1, ActivationType::Sigmoid});
    EXPECT_FALSE(model.desc.IsValid());
    EXPECT_EQ(CpuNeuralInference::PrepareWeights(model.desc, model.weights.data()).layerCount, 0u);
    model.desc.layers[1].inputSize = 1;
    EXPECT_TRUE(model.desc.IsValid());
}

TEST(Wave10RenderingShaders_InferenceBatchBounds)
{
    CpuNeuralInference::Initialize();
    auto model = LinearModel();
    auto layout = CpuNeuralInference::PrepareWeights(model.desc, model.weights.data());
    const float input[] = {1.0f, -2.0f};
    float output[] = {99.0f, 99.0f};
    CpuNeuralInference::EvaluateBatch(layout, input, output, UINT32_MAX);
    EXPECT_EQ(output[0], 99.0f);
    CpuNeuralInference::EvaluateBatch(layout, input, output, 2);
    EXPECT_EQ(output[0], 0.625f);
    EXPECT_EQ(output[1], -0.875f);
    layout.layerCount = kMaxNetworkLayers + 1;
    EXPECT_EQ(layout.GetOutputSize(), 0u);
    model.weights[0] = kBadFloat;
    EXPECT_TRUE(CpuNeuralInference::PrepareWeights(model.desc, model.weights.data()).data.empty());
}

TEST(Wave10RenderingShaders_WeightsRoundTripAndTruncation)
{
    WeightFile file;
    auto model = LinearModel();
    model.optimizer = {OptimizerKind::Adam, 7, {0.1f, 0.2f}, {0.3f, 0.4f}};
    ASSERT_TRUE(SaveWeights(model, file.path.string()));
    const auto restored = LoadWeights(file.path.string());
    EXPECT_TRUE(restored.weights == model.weights);
    EXPECT_TRUE(restored.optimizer.secondMoment == model.optimizer.secondMoment);
    EXPECT_EQ(restored.optimizer.stepCount, 7u);
    std::filesystem::resize_file(file.path, std::filesystem::file_size(file.path) - 1);
    EXPECT_TRUE(LoadWeights(file.path.string()).weights.empty());
}

TEST(Wave10RenderingShaders_WeightsRejectCorruptDescriptor)
{
    WeightFile file;
    const auto model = LinearModel();
    // v2 stores five 32-bit header words, then the layer input, output and activation words.
    for (const auto word : {2, 3, 5, 6, 7})
    {
        ASSERT_TRUE(SaveWeights(model, file.path.string()));
        file.Overwrite(word * 4, UINT32_MAX);
        EXPECT_TRUE(LoadWeights(file.path.string()).weights.empty());
    }
}

TEST(Wave10RenderingShaders_WeightsRejectNonFinitePayload)
{
    WeightFile file;
    auto model = LinearModel();
    ASSERT_TRUE(SaveWeights(model, file.path.string()));
    model.weights[1] = kInfinity;
    EXPECT_FALSE(SaveWeights(model, file.path.string()));
    EXPECT_TRUE(LoadWeights(file.path.string()).weights == LinearModel().weights);
    for (float invalid : {kBadFloat, kInfinity, -kInfinity})
    {
        file.Overwrite(8 * 4, invalid);
        EXPECT_TRUE(LoadWeights(file.path.string()).weights.empty());
    }
}

TEST(Wave10RenderingShaders_TrainingLearningRateIsTransactional)
{
    auto model = LinearModel();
    auto reference = model.weights;
    Trainer trainer, clean;
    trainer.Initialize(model.desc);
    clean.Initialize(model.desc);
    const float input = 0.25f, target = 0.9f;
    AdamConfig config;
    config.learningRate = kBadFloat;
    EXPECT_TRUE(std::isinf(trainer.TrainSample(model.weights, model.desc, &input, &target, LossType::MSE, config)));
    EXPECT_TRUE(model.weights == reference);
    trainer.TrainSample(model.weights, model.desc, &input, &target, LossType::MSE, {});
    clean.TrainSample(reference, model.desc, &input, &target, LossType::MSE, {});
    EXPECT_TRUE(model.weights == reference);
    EXPECT_FALSE(model.weights == LinearModel().weights);
}

TEST(Wave10RenderingShaders_TrainingLossAndGradientExplosion)
{
    auto model = LinearModel();
    Trainer trainer;
    trainer.Initialize(model.desc);
    const float input = 2.0f;
    for (float target : {kBadFloat, kInfinity, kLargest})
    {
        const auto before = trainer.GetGradients();
        EXPECT_TRUE(
            std::isinf(trainer.AccumulateGradient(model.weights.data(), model.desc, &input, &target, LossType::MSE)));
        EXPECT_TRUE(before == trainer.GetGradients());
    }
    const float target = 0.0f;
    ASSERT_TRUE(
        std::isfinite(trainer.AccumulateGradient(model.weights.data(), model.desc, &input, &target, LossType::MSE)));
    trainer.StepAdam(model.weights, {}, kLargest);
    trainer.StepSGD(model.weights, {}, kInfinity);
    EXPECT_TRUE(model.weights == LinearModel().weights);
}

TEST(Wave10RenderingShaders_GradientCheckFailsOnOverflow)
{
    const auto model = LinearModel();
    const float input = 1, target = 0;
    EXPECT_TRUE(Trainer::GradientCheck(model.desc, model.weights, &input, &target, LossType::MSE) < 1.e-3f);
    EXPECT_TRUE(
        std::isinf(Trainer::GradientCheck(model.desc, model.weights, &input, &target, LossType::MSE, kLargest)));
}

TEST(Wave10RenderingShaders_CacheInvalidWorldBounds)
{
    NeuralRadianceCache cache;
    RadianceCacheConfig config;
    config.hashTableSize = 17;
    config.worldMax = {1, 2, 3};
    for (float invalid : {2.0f, 3.0f, kBadFloat, -kInfinity})
    {
        config.worldMin = {0, invalid, 0};
        EXPECT_FALSE(cache.Initialize(config));
        EXPECT_FALSE(cache.IsInitialized());
        EXPECT_EQ(cache.GetStats().memoryUsageBytes, size_t{0});
    }
}

TEST(Wave10RenderingShaders_CacheZeroBatchAndClamp)
{
    ASSERT_TRUE(NeuralInferenceEngine::GetInstance().Initialize());
    NeuralRadianceCache cache;
    RadianceCacheConfig config;
    config.hashTableSize = 257;
    config.mlpHiddenLayers = 1;
    config.mlpHiddenSize = 16;
    config.worldMin = {0, 0, 0};
    config.worldMax = {1, 1, 1};
    ASSERT_TRUE(cache.Initialize(config));
    float result[6] = {17};
    cache.QueryBatchCPU(nullptr, nullptr, result, 0);
    cache.Update(nullptr, 0, 0);
    EXPECT_EQ(result[0], 17.0f);
    EXPECT_EQ(cache.GetStats().totalQueries, 0u);
    EXPECT_EQ(cache.GetStats().framesUpdated, 0u);
    const RadianceSample sample{{1, 1, 1}, {0, 1, 0}, {1, 0, 0}};
    cache.Update(&sample, 1, 0.016f);
    const float positions[] = {1, 1, 1, 500, 900, 1000};
    const float directions[] = {0, 1, 0, 0, 1, 0};
    cache.QueryBatchCPU(positions, directions, result, 2);
    EXPECT_EQ(cache.GetStats().totalSamplesProcessed, 1u);
    for (int i = 0; i < 3; ++i)
    {
        EXPECT_TRUE(std::isfinite(result[i]) && result[i] > 0);
        EXPECT_EQ(result[i], result[3 + i]);
    }
    cache.Shutdown();
}

TEST(Wave10RenderingShaders_CacheReinitializeRejectsInvalidGridAndNetwork)
{
    ASSERT_TRUE(NeuralInferenceEngine::GetInstance().Initialize());
    NeuralRadianceCache cache;
    RadianceCacheConfig config;
    config.hashTableSize = 17;
    config.mlpHiddenLayers = 1;
    config.mlpHiddenSize = 4;
    ASSERT_TRUE(cache.Initialize(config));
    const auto bytes = cache.GetStats().memoryUsageBytes;
    const auto reject = [&](auto field, auto value)
    {
        auto invalid = config;
        invalid.*field = value;
        EXPECT_FALSE(cache.Initialize(invalid));
        EXPECT_TRUE(cache.IsInitialized());
        EXPECT_EQ(cache.GetStats().memoryUsageBytes, bytes);
    };
    reject(&RadianceCacheConfig::hashTableSize, 0u);
    reject(&RadianceCacheConfig::hashTableSize, UINT32_MAX);
    reject(&RadianceCacheConfig::minResolution, 0.0f);
    reject(&RadianceCacheConfig::maxResolution, kInfinity);
    reject(&RadianceCacheConfig::mlpHiddenLayers, 0u);
    reject(&RadianceCacheConfig::mlpHiddenSize, 0u);
    reject(&RadianceCacheConfig::temporalBlend, kBadFloat);
    reject(&RadianceCacheConfig::temporalBlend, -0.1f);
    reject(&RadianceCacheConfig::temporalBlend, 1.1f);
    EXPECT_TRUE(cache.Initialize(config));
    cache.Shutdown();
}

TEST(Wave10RenderingShaders_CacheReinitializeRejectsInvalidLearningRate)
{
    ASSERT_TRUE(NeuralInferenceEngine::GetInstance().Initialize());
    NeuralRadianceCache cache;
    RadianceCacheConfig config;
    config.hashTableSize = 17;
    config.mlpHiddenLayers = 1;
    config.mlpHiddenSize = 4;
    ASSERT_TRUE(cache.Initialize(config));
    const RadianceSample sample{{1, 1, 1}, {0, 1, 0}, {1, 0, 0}};
    cache.Update(&sample, 1, 0.016f);
    float before[3]{};
    cache.QueryCPU(sample.position, sample.direction, before);
    const auto stats = cache.GetStats();
    ASSERT_EQ(stats.totalSamplesProcessed, 1u);
    for (float invalid : {-1.0f, kInfinity, -kInfinity, kBadFloat})
    {
        config.learningRate = invalid;
        EXPECT_FALSE(cache.Initialize(config));
        EXPECT_TRUE(cache.IsInitialized());
        EXPECT_EQ(cache.GetStats().memoryUsageBytes, stats.memoryUsageBytes);
        EXPECT_EQ(cache.GetStats().totalSamplesProcessed, stats.totalSamplesProcessed);
        EXPECT_EQ(cache.GetStats().framesUpdated, stats.framesUpdated);
        float after[3]{};
        cache.QueryCPU(sample.position, sample.direction, after);
        for (size_t c = 0; c < 3; ++c)
        {
            EXPECT_EQ(after[c], before[c]);
        }
    }
    EXPECT_EQ(cache.GetStats().totalQueries, stats.totalQueries + 4);
    cache.Shutdown();
}

TEST(Wave10RenderingShaders_CacheAllocationAndBatchTail)
{
    ASSERT_TRUE(NeuralInferenceEngine::GetInstance().Initialize());
    NeuralRadianceCache cache;
    RadianceCacheConfig config;
    config.hashTableSize = UINT32_MAX / kFeaturesPerEntry;
    EXPECT_FALSE(cache.Initialize(config));
    config.hashTableSize = 17;
    config.mlpHiddenLayers = 1;
    config.mlpHiddenSize = 4;
    ASSERT_TRUE(cache.Initialize(config));
    constexpr uint32_t count = 4097;
    std::vector<float> positions(count * 3, 0.5f);
    std::vector<float> directions(count * 3, 0.0f);
    std::vector<float> output(count * 3, -1.0f);
    directions.back() = 1.0f;
    float last[3]{};
    cache.QueryCPU(positions.data(), directions.data() + (count - 1) * 3, last);
    cache.QueryBatchCPU(positions.data(), directions.data(), output.data(), count);
    EXPECT_TRUE(output.front() > 0.0f);
    EXPECT_EQ(output.back(), last[2]);
    EXPECT_EQ(cache.GetStats().totalQueries, count + 1);
    cache.Shutdown();
}

TEST(Wave10RenderingShaders_TextureShapeOverflow)
{
    NeuralTextureCompressor codec;
    const uint8_t pixel[4]{};
    EXPECT_TRUE(codec.Compress(pixel, UINT32_MAX, UINT32_MAX).blockWeights.empty());
    NTCOptions options;
    options.blockSize = 4;
    EXPECT_TRUE(codec.Compress(pixel, 16384, 16384, options).blockWeights.empty());
    options.positionalFrequencies = UINT32_MAX;
    EXPECT_TRUE(codec.Compress(pixel, 1, 1, options).blockWeights.empty());
    options = {};
    options.learningRate = kBadFloat;
    EXPECT_TRUE(codec.Compress(pixel, 1, 1, options).blockWeights.empty());
    NeuralCompressedTexture tex;
    tex.header.width = tex.header.height = UINT32_MAX;
    EXPECT_EQ(tex.GetOriginalSize(), size_t{0});
    EXPECT_TRUE(codec.DecompressCPU(tex).empty());
}

TEST(Wave10RenderingShaders_TextureSigmoidAndCorruptBlock)
{
    ASSERT_TRUE(NeuralInferenceEngine::GetInstance().Initialize());
    NeuralTextureCompressor codec;
    NeuralCompressedTexture tex;
    auto& h = tex.header;
    h.width = 3;
    h.height = h.blockSize = 4;
    h.blocksX = h.blocksY = h.totalBlocks = 1;
    h.hiddenLayers = h.neuronsPerLayer = 1;
    h.positionalFrequencies = 0;
    h.inputSize = 2;
    h.weightsPerBlock = 11;
    tex.blockWeights.emplace_back(11, 0.0f);
    // Zero logits produce exactly 0.5 in every channel, including the cropped final column.
    const auto pixels = codec.DecompressCPU(tex);
    ASSERT_EQ(pixels.size(), size_t{48});
    for (uint8_t value : pixels)
    {
        EXPECT_EQ(value, 128);
    }
    tex.blockWeights[0][5] = kInfinity;
    EXPECT_TRUE(codec.DecompressCPU(tex).empty());
}

TEST(Wave10RenderingShaders_TextureDecodeRejectsNonFiniteOutputBeforeClamp)
{
    auto& engine = NeuralInferenceEngine::GetInstance();
    ASSERT_TRUE(engine.Initialize());
    NeuralTextureCompressor codec;
    NetworkDesc desc;
    desc.layers = {{2, 1, ActivationType::None}, {1, 1, ActivationType::None}, {1, 4, ActivationType::None}};
    const auto decode = GetDecodeBlock(DecodeBlockMember{});

    // Weights and biases are packed per layer. A finite control also checks both clamp endpoints.
    std::vector<float> weights{0, 0, 1, 2, 0, 0, 0, 0, 0, -1, 0.25f, 0.75f, 2};
    const auto finite = (codec.*decode)(weights, desc, 1, 0);
    EXPECT_TRUE(finite == std::vector<uint8_t>({0, 64, 191, 255}));

    // All uploaded weights stay finite. The second layer overflows, and the last
    // layer produces +Inf, -Inf, or NaN (0 * Inf) before byte conversion.
    weights[2] = kLargest;
    for (float multiplier : {1.0f, -1.0f, 0.0f})
    {
        for (size_t c = 0; c < 4; ++c)
        {
            weights[5 + c] = multiplier;
            weights[9 + c] = 0.0f;
        }
        const auto handle = engine.CreateNetwork(desc);
        ASSERT_TRUE(handle.IsValid());
        const bool uploaded = engine.UploadWeights(handle, weights);
        const float input[2] = {0.5f, 0.5f};
        float rawOutput[4]{};
        engine.EvaluateCPU(handle, input, rawOutput, 1);
        engine.DestroyNetwork(handle);
        ASSERT_TRUE(uploaded);
        if (multiplier == 0.0f)
        {
            EXPECT_TRUE(std::isnan(rawOutput[0]));
        }
        else
        {
            EXPECT_TRUE(std::isinf(rawOutput[0]));
            EXPECT_EQ(std::signbit(rawOutput[0]), multiplier < 0.0f);
        }
        EXPECT_TRUE((codec.*decode)(weights, desc, 1, 0).empty());
    }
}

TEST(Wave10RenderingShaders_BloomMipExtents)
{
    EXPECT_EQ(BloomEffect::ComputeMipCount(0, 0, 8), 0);
    EXPECT_EQ(BloomEffect::ComputeMipCount(16, 0, 8), 0);
    EXPECT_EQ(BloomEffect::ComputeMipCount(1, 1, 8), 1);
    EXPECT_EQ(BloomEffect::ComputeMipCount(1024, 1024, INT32_MAX), BloomEffect::kMaxMips);
    EXPECT_EQ(BloomEffect::ComputeMipCount(1024, 1024, 2), 2);
}

TEST(Wave10RenderingShaders_BloomHardAndSoftKnee)
{
    BloomEffectSettings settings;
    settings.threshold = 2;
    settings.softKnee = -0.5f;
    const auto hard = settings.ThresholdParameters();
    EXPECT_EQ(hard[1], 0.0f);
    EXPECT_EQ(hard[3], 0.0f);
    settings.softKnee = 0.25f;
    const auto soft = settings.ThresholdParameters();
    EXPECT_EQ(soft[1], 0.5f);
    EXPECT_EQ(soft[2], 1.0f);
    EXPECT_EQ(soft[3], 0.5f);
    settings.threshold = kBadFloat;
    settings.intensity = kInfinity;
    settings.softKnee = -kInfinity;
    settings.Sanitize();
    EXPECT_TRUE(std::isfinite(settings.threshold) && settings.threshold >= 0.0f);
    EXPECT_EQ(settings.intensity, 0.0f);
    EXPECT_EQ(settings.softKnee, 0.0f);
}

TEST(Wave10RenderingShaders_ClusterGridAndDepthBounds)
{
    ScopedService<ClusteredLightCulling> service;
    ClusterConfig config;
    config.gridX = config.gridY = UINT32_MAX;
    EXPECT_FALSE(service.instance.Initialize(config));
    EXPECT_EQ(BuildClusteredConstants(config, 0, 1, 0).totalClusters, 0u);
    config.gridX = 0;
    EXPECT_FALSE(service.instance.Initialize(config));
    config = {};
    const auto cb = BuildClusteredConstants(config, kBadFloat, 0, UINT32_MAX);
    EXPECT_TRUE(cb.nearZ > 0 && cb.farZ > cb.nearZ);
    EXPECT_TRUE(std::isfinite(cb.logFarOverNear) && cb.logFarOverNear > 0);
    EXPECT_EQ(cb.activeLightCount, config.maxTotalLights);
    const auto extreme = BuildClusteredConstants(config, 1.e-25f, 1.e25f, 3);
    EXPECT_TRUE(std::abs(extreme.logFarOverNear - 166.0964f) < 0.001f);
}

TEST(Wave10RenderingShaders_ClusterLightFilteringAndGPUIndices)
{
    ScopedService<ClusteredLightCulling> service;
    auto& culling = service.instance;
    ASSERT_TRUE(culling.Initialize({1, 1, 1, 1, 2}));
    LightData light;
    light.position = {0, 0, 5};
    for (float radius : {0.0f, -1.0f, kBadFloat, kInfinity})
    {
        light.radius = radius;
        culling.AddLight(light);
    }
    light.radius = 1;
    light.position.x = kBadFloat;
    culling.AddLight(light);
    EXPECT_EQ(culling.GetActiveLightCount(), 0u);
    light.position.x = 0;
    for (int i = 0; i < 3; ++i)
    {
        light.intensity = static_cast<float>(i + 1);
        culling.AddLight(light);
    }
    culling.Update(IdentityTransform(), IdentityTransform(), 1, 10);
    const auto gpu = BuildClusteredLightGPUData(culling);
    ASSERT_EQ(gpu.lights.size(), size_t{2});
    EXPECT_EQ(gpu.lights[1].intensity, 2.0f);
    ASSERT_EQ(gpu.lightIndexList.size(), size_t{1});
    EXPECT_EQ(gpu.lightIndexList[0], 0u);
    culling.ClearLights();
    EXPECT_TRUE(BuildClusteredLightGPUData(culling).lightIndexList.empty());
}

TEST(Wave10RenderingShaders_ClusterSuspensionClearsPreviousFrame)
{
    ScopedService<ClusteredLightCulling> service;
    auto& culling = service.instance;
    ASSERT_TRUE(culling.Initialize({1, 1, 2, 4, 4}));
    LightData light;
    light.position = {0, 0, 5};
    light.radius = 0.5f;
    culling.AddLight(light);
    const auto identity = IdentityTransform();
    for (float nearZ : {0.0f, -1.0f, 100.0f, kBadFloat})
    {
        culling.Update(identity, identity, 1, 100, 640, 480);
        EXPECT_EQ(culling.GetClusterLightCount(0), 1u);
        EXPECT_EQ(culling.GetClusterLightCount(1), 0u);
        culling.Update(identity, identity, nearZ, 100);
        EXPECT_EQ(culling.GetClusterLightCount(0), 0u);
    }
    culling.Update(identity, identity, 1, 100);
    culling.Update(identity, identity, 1, 100, 0, 0);
    EXPECT_EQ(culling.GetClusterLightCount(0), 0u);
}

TEST(Wave10RenderingShaders_TerrainResolutionAndSnapping)
{
    ScopedService<ClipmapTerrain> service;
    auto& terrain = service.instance;
    EXPECT_FALSE(terrain.Initialize(4, UINT32_MAX, 1.0f));
    EXPECT_FALSE(terrain.Initialize(UINT32_MAX, 8, 1.0f));
    EXPECT_FALSE(terrain.Initialize(1, 8, kBadFloat));
    ASSERT_TRUE(terrain.Initialize(2, 8, 0.5f));
    terrain.Update({1.75f, 0.0f, -0.1f});
    EXPECT_EQ(terrain.GetLevel(0).center.x, 1.5f);
    EXPECT_EQ(terrain.GetLevel(0).center.z, -0.5f);
    terrain.Update({kBadFloat, 0, 7.0f});
    EXPECT_EQ(terrain.GetLevel(0).center.z, -0.5f);
    terrain.Update({kLargest, 0, -kLargest});
    EXPECT_TRUE(std::isfinite(terrain.GetLevel(1).center.x));
    EXPECT_TRUE(std::isfinite(terrain.GetLevel(1).center.z));
}

TEST(Wave10RenderingShaders_TerrainClampedHeightmap)
{
    ScopedService<ClipmapTerrain> service;
    auto& terrain = service.instance;
    ASSERT_TRUE(terrain.Initialize(1, 8, 1));
    terrain.SetHeightmapData({1, 2, 3, 4}, 2, 2);
    EXPECT_EQ(terrain.SampleHeight(-kLargest, -kLargest), 1.0f);
    EXPECT_EQ(terrain.SampleHeight(kLargest, kLargest), 4.0f);
    EXPECT_EQ(terrain.SampleHeight(0, 0), 2.5f);
    terrain.SetHeightmapData({1}, 2, 2);
    EXPECT_EQ(terrain.SampleHeight(0, 0), 2.5f);
    EXPECT_EQ(terrain.SampleHeight(kBadFloat, 1), 0.0f);
}

TEST(Wave10RenderingShaders_ProbeVolumeInvalidSpacingAndLOD)
{
    AdaptiveProbeVolumes volume;
    APVSettings settings;
    settings.streamingDistance = kBadFloat;
    EXPECT_FALSE(volume.Initialize(settings));
    settings.streamingDistance = 0;
    EXPECT_FALSE(volume.Initialize(settings));
    ASSERT_TRUE(volume.Initialize({}));
    EXPECT_FALSE(volume.CreateBrick(0, 0, 0, BrickLOD::Count));
    EXPECT_FALSE(volume.CreateBrick(0, 0, 0, static_cast<BrickLOD>(255)));
    EXPECT_EQ(volume.GetLoadedBrickCount(), 0u);
    EXPECT_EQ(volume.SampleIrradiance(kLargest, 0, 0, 0, 1, 0).r, 0.f);
}

TEST(Wave10RenderingShaders_ProbeVolumeNormalizesSurvivingCorners)
{
    AdaptiveProbeVolumes volume;
    ASSERT_TRUE(volume.Initialize({}));
    ASSERT_TRUE(volume.CreateBrick(0, 0, 0, BrickLOD::Fine));
    const BrickID id{0, 0, 0, BrickLOD::Fine};
    const float dc[APV_SH_COEFFICIENTS] = {1};
    volume.SetProbeData(id, 0, 0, 0, dc, dc, dc);
    std::array<float, APV_PROBES_PER_BRICK> distances;
    distances.fill(-1);
    distances[0] = 1;
    std::array<float, 3 * APV_PROBES_PER_BRICK> normals{};
    volume.ApplyVirtualOffsets(id, distances.data(), normals.data());
    // Only the origin remains valid, even at a point where its original weight is tiny.
    const auto sample = volume.SampleIrradiance(0.999f, 0.999f, 0.999f, 0, 1, 0);
    EXPECT_TRUE(std::abs(sample.r - 0.886227f) < 1.e-5f);
    EXPECT_EQ(sample.g, sample.r);
    EXPECT_EQ(sample.b, sample.r);
    distances[0] = -1;
    volume.ApplyVirtualOffsets(id, distances.data(), normals.data());
    EXPECT_EQ(volume.SampleIrradiance(0.5f, 0.5f, 0.5f, 0, 1, 0).r, 0.0f);
}

TEST(Wave10RenderingShaders_SubdivisionExcludesInvalidParentProbes)
{
    AdaptiveProbeVolumes volume;
    ASSERT_TRUE(volume.Initialize({}));
    ASSERT_TRUE(volume.CreateBrick(0, 0, 0, BrickLOD::Medium));
    const BrickID id{0, 0, 0, BrickLOD::Medium};
    const float dc[APV_SH_COEFFICIENTS] = {1};
    volume.SetProbeData(id, 0, 0, 0, dc, dc, dc);
    std::array<float, APV_PROBES_PER_BRICK> distances;
    distances.fill(-1);
    distances[0] = 1;
    std::array<float, 3 * APV_PROBES_PER_BRICK> normals{};
    volume.ApplyVirtualOffsets(id, distances.data(), normals.data());
    ASSERT_TRUE(volume.SubdivideBrick(0, 0, 0, BrickLOD::Medium));
    const auto sample = volume.SampleIrradiance(1, 1, 1, 0, 1, 0);
    EXPECT_TRUE(std::abs(sample.r - 0.886227f) < 1.e-5f);
    EXPECT_EQ(volume.SampleIrradiance(2, 2, 2, 0, 1, 0).r, 0.0f);
}

TEST(Wave10RenderingShaders_ComputeCycleRejectsWholeBatch)
{
    ScopedService<AsyncComputeScheduler> service;
    auto& scheduler = service.instance;
    ASSERT_TRUE(scheduler.Initialize());
    const auto root = scheduler.SubmitComputeWork({});
    ASSERT_TRUE(root.IsValid());
    ComputeWorkItem a, b;
    a.dependencies = {{root.id + 2}};
    const auto first = scheduler.SubmitComputeWork(a);
    b.dependencies = {first};
    const auto second = scheduler.SubmitComputeWork(b);
    ASSERT_EQ(second.id, a.dependencies.front().id);
    scheduler.Flush();
    const auto stats = scheduler.GetStats();
    EXPECT_EQ(stats.dependencyErrors, 1u);
    EXPECT_EQ(stats.rejectedItems, 3u);
    EXPECT_EQ(stats.dispatchesThisFrame, 0u);
    EXPECT_EQ(stats.pendingItems, 0u);
}

TEST(Wave10RenderingShaders_ComputeSelfLoopAndDuplicateDependency)
{
    ScopedService<AsyncComputeScheduler> service;
    auto& scheduler = service.instance;
    ASSERT_TRUE(scheduler.Initialize());
    const auto root = scheduler.SubmitComputeWork({});
    ComputeWorkItem work;
    work.dependencies = {{root.id + 1}};
    ASSERT_EQ(scheduler.SubmitComputeWork(work).id, root.id + 1);
    scheduler.Flush();
    EXPECT_EQ(scheduler.GetStats().dependencyErrors, 1u);
    scheduler.BeginFrame();
    const auto next = scheduler.SubmitComputeWork({});
    work.dependencies = {next, next};
    scheduler.SubmitComputeWork(work);
    scheduler.Flush();
    EXPECT_EQ(scheduler.GetStats().dependencyErrors, 1u);
    EXPECT_EQ(scheduler.GetStats().rejectedItems, 2u);
}

TEST(Wave10RenderingShaders_ComputeCrossFlushAndFrameReset)
{
    ScopedService<AsyncComputeScheduler> service;
    auto& scheduler = service.instance;
    ASSERT_TRUE(scheduler.Initialize());
    int value = 0;
    ComputeWorkItem producer;
    producer.executeCPU = [&value]()
    {
        value = 21;
        return true;
    };
    const auto first = scheduler.SubmitComputeWork(producer);
    scheduler.Flush();
    ComputeWorkItem dependent;
    dependent.dependencies = {first};
    dependent.executeCPU = [&value]()
    {
        value *= 2;
        return true;
    };
    scheduler.SubmitComputeWork(dependent);
    scheduler.Flush();
    EXPECT_EQ(value, 42);
    EXPECT_EQ(scheduler.GetStats().dispatchesThisFrame, 2u);
    scheduler.SubmitComputeWork({});
    scheduler.BeginFrame();
    EXPECT_EQ(scheduler.GetStats().pendingItems, 0u);
    EXPECT_EQ(scheduler.GetStats().dispatchesThisFrame, 0u);
    scheduler.SubmitComputeWork(dependent);
    scheduler.Flush();
    EXPECT_EQ(value, 42);
    EXPECT_EQ(scheduler.GetStats().dependencyErrors, 1u);
    EXPECT_EQ(scheduler.GetStats().totalDispatches, 2u);
    scheduler.Shutdown();
    ASSERT_TRUE(scheduler.Initialize());
    EXPECT_FALSE(scheduler.SubmitComputeWork({}) == first);
}

TEST(Wave10RenderingShaders_ComputeSkippedShaderBlocksDescendantsOnly)
{
    ScopedService<AsyncComputeScheduler> service;
    auto& scheduler = service.instance;
    ASSERT_TRUE(scheduler.Initialize());
    ComputeWorkItem producer;
    producer.shaderName = "Unregistered";
    const auto skipped = scheduler.SubmitComputeWork(producer);
    ASSERT_TRUE(skipped.IsValid());

    int calls = 0;
    ComputeWorkItem work;
    work.executeCPU = [&calls]()
    {
        ++calls;
        return true;
    };
    const auto independent = scheduler.SubmitComputeWork(work);
    work.dependencies = {independent, skipped};
    const auto consumer = scheduler.SubmitComputeWork(work);
    work.dependencies = {consumer};
    const auto descendant = scheduler.SubmitComputeWork(work);
    ASSERT_TRUE(descendant.IsValid());
    scheduler.Flush();
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(scheduler.GetStats().dispatchesThisFrame, 1u);
    EXPECT_EQ(scheduler.GetStats().rejectedItems, 3u);

    for (const auto handle : {skipped, consumer, descendant})
    {
        work.dependencies = {handle};
        ASSERT_TRUE(scheduler.SubmitComputeWork(work).IsValid());
        scheduler.Flush();
    }
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(scheduler.GetStats().totalDispatches, 1u);
    EXPECT_EQ(scheduler.GetStats().rejectedItems, 6u);
}

TEST(Wave10RenderingShaders_ComputeFailedCallbackAndZeroGroupsCannotReleaseConsumer)
{
    ScopedService<AsyncComputeScheduler> service;
    auto& scheduler = service.instance;
    ASSERT_TRUE(scheduler.Initialize());
    int attempts = 0;
    ComputeWorkItem producer;
    producer.executeCPU = [&attempts]()
    {
        ++attempts;
        return false;
    };
    const auto failed = scheduler.SubmitComputeWork(producer);
    ASSERT_TRUE(failed.IsValid());
    bool consumed = false;
    ComputeWorkItem consumer;
    consumer.dependencies = {failed};
    consumer.executeCPU = [&consumed]()
    {
        consumed = true;
        return true;
    };
    ASSERT_TRUE(scheduler.SubmitComputeWork(consumer).IsValid());
    scheduler.Flush();
    EXPECT_EQ(attempts, 1);
    EXPECT_FALSE(consumed);
    EXPECT_EQ(scheduler.GetStats().rejectedItems, 2u);

    producer.threadGroupsZ = 0;
    const auto invalid = scheduler.SubmitComputeWork(producer);
    EXPECT_FALSE(invalid.IsValid());
    consumer.dependencies = {invalid};
    ASSERT_TRUE(scheduler.SubmitComputeWork(consumer).IsValid());
    scheduler.Flush();
    EXPECT_EQ(attempts, 1);
    EXPECT_FALSE(consumed);
    EXPECT_EQ(scheduler.GetStats().dependencyErrors, 1u);
    EXPECT_EQ(scheduler.GetStats().totalDispatches, 0u);
}
