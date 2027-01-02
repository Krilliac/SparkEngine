/**
 * @file ShaderGraphCompiler.cpp
 * @brief Node graph to HLSL compilation — topological traversal + code emission
 */

#include "ShaderGraphCompiler.h"
#include "../../Utils/LogMacros.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace Spark::Graphics
{
    namespace
    {
        float SafeInputDefault(const ShaderNode& node, size_t inputIndex, size_t componentIndex) noexcept
        {
            if (inputIndex < node.inputs.size() && componentIndex < 4)
            {
                return node.inputs[inputIndex].defaultValue[componentIndex];
            }
            return 0.0f;
        }

        uint64_t InputKey(uint32_t node, uint32_t pin) noexcept
        {
            return (uint64_t{node} << 32) | pin;
        }

        // Missing default values are allowed. Connections must address pins the emitter actually consumes.
        int InputCount(ShaderNodeType type) noexcept
        {
            using T = ShaderNodeType;
            switch (type)
            {
            case T::ConstantFloat:
            case T::ConstantVec2:
            case T::ConstantVec3:
            case T::ConstantVec4:
            case T::ConstantColor:
            case T::Time:
            case T::UVCoords:
            case T::WorldPosition:
            case T::WorldNormal:
            case T::CameraVector:
                return 0;
            case T::TextureSample:
            case T::Normalize:
            case T::Length:
            case T::Sqrt:
            case T::Sin:
            case T::Cos:
            case T::Tan:
            case T::Saturate:
            case T::Fresnel:
            case T::Noise:
            case T::SplitVector:
                return 1;
            case T::Add:
            case T::Subtract:
            case T::Multiply:
            case T::Divide:
            case T::DotProduct:
            case T::CrossProduct:
            case T::Distance:
            case T::Power:
            case T::UnlitOutput:
                return 2;
            case T::Lerp:
            case T::Clamp:
                return 3;
            case T::CombineVector:
                return 4;
            case T::SurfaceOutput:
                return 6;
            default:
                return -1;
            }
        }

        int OutputArity(ShaderNodeType type) noexcept
        {
            switch (type)
            {
            case ShaderNodeType::ConstantFloat:
            case ShaderNodeType::Time:
            case ShaderNodeType::DotProduct:
            case ShaderNodeType::Length:
            case ShaderNodeType::Distance:
            case ShaderNodeType::Fresnel:
            case ShaderNodeType::Noise:
            case ShaderNodeType::SplitVector:
                return 1;
            case ShaderNodeType::ConstantVec2:
            case ShaderNodeType::UVCoords:
                return 2;
            case ShaderNodeType::ConstantVec3:
            case ShaderNodeType::ConstantColor:
            case ShaderNodeType::WorldPosition:
            case ShaderNodeType::WorldNormal:
            case ShaderNodeType::CameraVector:
            case ShaderNodeType::CrossProduct:
                return 3;
            default:
                return 4;
            }
        }

        std::string CoerceArity(const std::string& expr, int fromArity, int toArity)
        {
            if (fromArity == toArity)
            {
                return expr;
            }
            if (toArity == 1)
            {
                return "(" + expr + ").x";
            }
            if (toArity == 2)
            {
                if (fromArity == 1)
                {
                    return "float2(" + expr + ", " + expr + ")";
                }
                return "(" + expr + ").xy";
            }
            if (toArity == 3)
            {
                if (fromArity == 1)
                {
                    return "float3(" + expr + ", " + expr + ", " + expr + ")";
                }
                if (fromArity == 2)
                {
                    return "float3(" + expr + ", 0.0)";
                }
                return "(" + expr + ").xyz";
            }
            // toArity == 4
            if (fromArity == 1)
            {
                return "float4(" + expr + ", " + expr + ", " + expr + ", " + expr + ")";
            }
            if (fromArity == 2)
            {
                return "float4(" + expr + ", 0.0, 1.0)";
            }
            return "float4(" + expr + ", 1.0)";
        }

        std::string FormatDefaultLiteral(const ShaderNode& node, uint32_t inputIndex, int targetArity)
        {
            std::ostringstream ss;
            ss.imbue(std::locale::classic());
            ss << std::showpoint << std::setprecision(std::numeric_limits<float>::max_digits10);
            const float x = SafeInputDefault(node, inputIndex, 0);
            const float y = SafeInputDefault(node, inputIndex, 1);
            const float z = SafeInputDefault(node, inputIndex, 2);
            const float w = SafeInputDefault(node, inputIndex, 3);
            if (targetArity == 1)
            {
                ss << x;
            }
            else if (targetArity == 2)
            {
                ss << "float2(" << x << ", " << y << ")";
            }
            else if (targetArity == 3)
            {
                ss << "float3(" << x << ", " << y << ", " << z << ")";
            }
            else
            {
                ss << "float4(" << x << ", " << y << ", " << z << ", " << w << ")";
            }
            return ss.str();
        }

        // Visit the active output first to preserve texture ordering. Check disconnected components too,
        // but do not emit them. Completed nodes cache their longest path, including shared subgraphs.
        bool SortGraph(const ShaderGraphInput& graph, uint32_t outputID, std::vector<uint32_t>& order,
                       std::vector<std::string>& errors)
        {
            std::unordered_map<uint32_t, std::vector<uint32_t>> dependencies;
            for (const auto& link : graph.connections)
            {
                dependencies[link.toNodeID].push_back(link.fromNodeID);
            }
            struct Frame
            {
                uint32_t id;
                size_t next = 0;
                size_t depth = 1;
            };
            std::vector<Frame> stack;
            std::unordered_map<uint32_t, size_t> depths; // absent = new, zero = visiting
            for (size_t root = 0; root <= graph.nodes.size(); ++root)
            {
                const uint32_t id = root == 0 ? outputID : graph.nodes[root - 1].id;
                if (!depths.emplace(id, 0).second)
                {
                    continue;
                }
                stack.push_back({id});
                while (!stack.empty())
                {
                    auto& frame = stack.back();
                    const auto& inputs = dependencies[frame.id];
                    if (frame.next < inputs.size())
                    {
                        const uint32_t source = inputs[frame.next];
                        const auto [it, inserted] = depths.emplace(source, 0);
                        if (inserted)
                        {
                            stack.push_back({source});
                            continue;
                        }
                        if (it->second == 0)
                        {
                            errors.emplace_back("Cycle detected in shader graph");
                            return false;
                        }
                        frame.depth = std::max(frame.depth, it->second + 1);
                        if (frame.depth > ShaderGraphCompiler::MaxDepth)
                        {
                            errors.emplace_back("Shader graph exceeds maximum depth");
                            return false;
                        }
                        ++frame.next;
                        continue;
                    }
                    depths[frame.id] = frame.depth;
                    if (root == 0)
                    {
                        order.push_back(frame.id);
                    }
                    stack.pop_back();
                }
            }
            return true;
        }
    } // namespace

    std::string ShaderGraphCompiler::VarName(uint32_t nodeID, uint32_t socketIndex)
    {
        return "node" + std::to_string(nodeID) + "_out" + std::to_string(socketIndex);
    }

    std::string ShaderGraphCompiler::ResolveInputTyped(const ShaderNode& node, uint32_t pin, int arity,
                                                       const NodeMap& nodes, const InputMap& links)
    {
        const auto it = links.find(InputKey(node.id, pin));
        if (it == links.end())
        {
            return FormatDefaultLiteral(node, pin, arity);
        }
        const auto& link = *it->second;
        return CoerceArity(VarName(link.fromNodeID, link.fromSocketIndex), OutputArity(nodes.at(link.fromNodeID)->type),
                           arity);
    }

    void ShaderGraphCompiler::EmitNode(const ShaderNode& node, std::ostringstream& code, int& textureSlot,
                                       const NodeMap& nodes, const InputMap& links)
    {
        auto resolveTyped = [&](uint32_t pin, int arity) { return ResolveInputTyped(node, pin, arity, nodes, links); };

        std::string out0 = VarName(node.id, 0);

        switch (node.type)
        {
        case ShaderNodeType::ConstantFloat:
            code << "    float " << out0 << " = " << SafeInputDefault(node, 0, 0) << ";\n";
            break;

        case ShaderNodeType::ConstantVec2:
            code << "    float2 " << out0 << " = float2(" << SafeInputDefault(node, 0, 0) << ", "
                 << SafeInputDefault(node, 0, 1) << ");\n";
            break;

        case ShaderNodeType::ConstantVec3:
        case ShaderNodeType::ConstantColor:
            code << "    float3 " << out0 << " = float3(" << SafeInputDefault(node, 0, 0) << ", "
                 << SafeInputDefault(node, 0, 1) << ", " << SafeInputDefault(node, 0, 2) << ");\n";
            break;

        case ShaderNodeType::ConstantVec4:
            code << "    float4 " << out0 << " = float4(" << SafeInputDefault(node, 0, 0) << ", "
                 << SafeInputDefault(node, 0, 1) << ", " << SafeInputDefault(node, 0, 2) << ", "
                 << SafeInputDefault(node, 0, 3) << ");\n";
            break;

        case ShaderNodeType::TextureSample:
        {
            std::string uv = resolveTyped(0, 2);
            code << "    float4 " << out0 << " = tex" << textureSlot << ".Sample(linearSampler, " << uv << ");\n";
            textureSlot++;
            break;
        }

        case ShaderNodeType::Time:
            code << "    float " << out0 << " = Time;\n";
            break;

        case ShaderNodeType::UVCoords:
            code << "    float2 " << out0 << " = input.TexCoord;\n";
            break;

        case ShaderNodeType::WorldPosition:
            code << "    float3 " << out0 << " = input.WorldPos;\n";
            break;

        case ShaderNodeType::WorldNormal:
            code << "    float3 " << out0 << " = input.Normal;\n";
            break;

        case ShaderNodeType::CameraVector:
            code << "    float3 " << out0 << " = SafeDirection(CameraPos - input.WorldPos);\n";
            break;

        // Math operations
        case ShaderNodeType::Add:
            code << "    float4 " << out0 << " = " << resolveTyped(0, 4) << " + " << resolveTyped(1, 4) << ";\n";
            break;

        case ShaderNodeType::Subtract:
            code << "    float4 " << out0 << " = " << resolveTyped(0, 4) << " - " << resolveTyped(1, 4) << ";\n";
            break;

        case ShaderNodeType::Multiply:
            code << "    float4 " << out0 << " = " << resolveTyped(0, 4) << " * " << resolveTyped(1, 4) << ";\n";
            break;

        case ShaderNodeType::Divide:
            code << "    float4 " << out0 << " = " << resolveTyped(0, 4) << " / SafeDivideDenominator("
                 << resolveTyped(1, 4) << ");\n";
            break;

        case ShaderNodeType::DotProduct:
            code << "    float " << out0 << " = dot(" << resolveTyped(0, 3) << ", " << resolveTyped(1, 3) << ");\n";
            break;

        case ShaderNodeType::CrossProduct:
            code << "    float3 " << out0 << " = cross(" << resolveTyped(0, 3) << ", " << resolveTyped(1, 3) << ");\n";
            break;

        case ShaderNodeType::Normalize:
            code << "    float4 " << out0 << " = float4(SafeDirection(" << resolveTyped(0, 3) << "), 0.0);\n";
            break;

        case ShaderNodeType::Length:
            code << "    float " << out0 << " = length(" << resolveTyped(0, 3) << ");\n";
            break;

        case ShaderNodeType::Distance:
            code << "    float " << out0 << " = distance(" << resolveTyped(0, 3) << ", " << resolveTyped(1, 3)
                 << ");\n";
            break;

        case ShaderNodeType::Power:
            code << "    float4 " << out0 << " = pow(max(abs(" << resolveTyped(0, 4)
                 << "), float4(1e-6, 1e-6, 1e-6, 1e-6)), " << resolveTyped(1, 4) << ");\n";
            break;

        case ShaderNodeType::Sqrt:
            code << "    float4 " << out0 << " = sqrt(abs(" << resolveTyped(0, 4) << "));\n";
            break;

        case ShaderNodeType::Sin:
            code << "    float4 " << out0 << " = sin(" << resolveTyped(0, 4) << ");\n";
            break;

        case ShaderNodeType::Cos:
            code << "    float4 " << out0 << " = cos(" << resolveTyped(0, 4) << ");\n";
            break;

        case ShaderNodeType::Tan:
            code << "    float4 " << out0 << " = tan(" << resolveTyped(0, 4) << ");\n";
            break;

        case ShaderNodeType::Lerp:
            code << "    float4 " << out0 << " = lerp(" << resolveTyped(0, 4) << ", " << resolveTyped(1, 4) << ", "
                 << resolveTyped(2, 1) << ");\n";
            break;

        case ShaderNodeType::Clamp:
            code << "    float4 " << out0 << " = clamp(" << resolveTyped(0, 4) << ", " << resolveTyped(1, 4) << ", "
                 << resolveTyped(2, 4) << ");\n";
            break;

        case ShaderNodeType::Saturate:
            code << "    float4 " << out0 << " = saturate(" << resolveTyped(0, 4) << ");\n";
            break;

        case ShaderNodeType::Fresnel:
            code << "    float " << out0
                 << " = pow(1.0 - saturate(dot(SafeDirection(input.Normal), SafeDirection(CameraPos - "
                    "input.WorldPos))), max("
                 << resolveTyped(0, 1) << ", 0.001));\n";
            break;

        case ShaderNodeType::Noise:
        {
            std::string p = resolveTyped(0, 2);
            code << "    float " << out0 << " = frac(sin(dot(" << p << ", float2(12.9898, 78.233))) * 43758.5453);\n";
            break;
        }

        case ShaderNodeType::SplitVector:
        {
            std::string in0 = resolveTyped(0, 4);
            code << "    float " << VarName(node.id, 0) << " = " << in0 << ".x;\n";
            code << "    float " << VarName(node.id, 1) << " = " << in0 << ".y;\n";
            code << "    float " << VarName(node.id, 2) << " = " << in0 << ".z;\n";
            code << "    float " << VarName(node.id, 3) << " = " << in0 << ".w;\n";
            break;
        }

        case ShaderNodeType::CombineVector:
            code << "    float4 " << out0 << " = float4(" << resolveTyped(0, 1) << ", " << resolveTyped(1, 1) << ", "
                 << resolveTyped(2, 1) << ", " << resolveTyped(3, 1) << ");\n";
            break;

        // Output nodes handled separately
        case ShaderNodeType::SurfaceOutput:
        case ShaderNodeType::UnlitOutput:
            break;

        default:
            code << "    // Unknown node type " << static_cast<uint32_t>(node.type) << "\n";
            code << "    float4 " << out0 << " = float4(1, 0, 1, 1); // Magenta = error\n";
            break;
        }
    }

    ShaderGraphOutput ShaderGraphCompiler::Compile(const ShaderGraphInput& graph)
    {
        ShaderGraphOutput output;
        if (graph.nodes.size() > MaxNodes || graph.connections.size() > graph.nodes.size() * 6 ||
            graph.materialName.size() > 4096)
        {
            output.errors.emplace_back("Shader graph exceeds size limits");
            return output;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "Compiling shader graph '%s' (%zu nodes, %zu connections)",
                       graph.materialName.c_str(), graph.nodes.size(), graph.connections.size());

        // Find output node
        uint32_t outputNodeID = graph.surfaceOutputNodeID;
        bool isPBR = true;
        if (outputNodeID == 0)
        {
            outputNodeID = graph.unlitOutputNodeID;
            isPBR = false;
        }
        if (outputNodeID == 0)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "No output node found in shader graph '%s'",
                            graph.materialName.c_str());
            output.errors.push_back("No output node found in graph");
            return output;
        }

        NodeMap nodeMap;
        nodeMap.reserve(graph.nodes.size());
        for (const auto& node : graph.nodes)
        {
            if (!nodeMap.emplace(node.id, &node).second)
            {
                output.errors.emplace_back("Duplicate shader node ID");
                return output;
            }
            if (InputCount(node.type) < 0 || node.inputs.size() > 6)
            {
                output.errors.emplace_back("Invalid shader node type or input count");
                return output;
            }
            for (const auto& input : node.inputs)
            {
                for (const float value : input.defaultValue)
                {
                    if (!std::isfinite(value))
                    {
                        output.errors.emplace_back("Non-finite shader node parameter");
                        return output;
                    }
                }
            }
        }
        const auto validOutput = [&](uint32_t id, ShaderNodeType type)
        { return id == 0 || (nodeMap.contains(id) && nodeMap.at(id)->type == type); };
        if (!validOutput(graph.surfaceOutputNodeID, ShaderNodeType::SurfaceOutput) ||
            !validOutput(graph.unlitOutputNodeID, ShaderNodeType::UnlitOutput))
        {
            output.errors.emplace_back("Missing or mismatched shader output node");
            return output;
        }
        const auto* outputNode = nodeMap.at(outputNodeID);
        InputMap inputConnections;
        inputConnections.reserve(graph.connections.size());
        for (const auto& link : graph.connections)
        {
            if (!nodeMap.contains(link.fromNodeID) || !nodeMap.contains(link.toNodeID))
            {
                output.errors.emplace_back("Shader connection references a missing node");
                return output;
            }
            const auto source = nodeMap.at(link.fromNodeID)->type;
            const auto dest = nodeMap.at(link.toNodeID)->type;
            if (source == ShaderNodeType::SurfaceOutput || source == ShaderNodeType::UnlitOutput ||
                link.fromSocketIndex >= (source == ShaderNodeType::SplitVector ? 4u : 1u) ||
                link.toSocketIndex >= static_cast<uint32_t>(InputCount(dest)))
            {
                output.errors.emplace_back("Invalid shader connection pin");
                return output;
            }
            if (!inputConnections.emplace(InputKey(link.toNodeID, link.toSocketIndex), &link).second)
            {
                output.errors.emplace_back("Multiple connections to a shader input");
                return output;
            }
        }
        for (const auto& node : graph.nodes)
        {
            for (uint32_t pin = 0; pin < node.inputs.size(); ++pin)
            {
                if (node.inputs[pin].isConnected && !inputConnections.contains(InputKey(node.id, pin)))
                {
                    output.errors.emplace_back("Shader input marked connected without a link");
                    return output;
                }
            }
        }
        std::vector<uint32_t> sortedIDs;
        if (!SortGraph(graph, outputNodeID, sortedIDs, output.errors))
        {
            return output;
        }

        // Count texture slots needed
        int textureSlot = 0;
        for (uint32_t id : sortedIDs)
        {
            auto it = nodeMap.find(id);
            if (it != nodeMap.end() && it->second->type == ShaderNodeType::TextureSample)
            {
                if (++output.textureSlotCount > 128)
                {
                    output.errors.emplace_back("Too many shader texture slots");
                    return output;
                }
            }
        }

        // ================================================================
        // Vertex shader (standard PBR pass-through)
        // ================================================================
        output.vertexShader = R"(// Auto-generated vertex shader
cbuffer PerFrame : register(b0) { float4x4 ViewProjection; float3 CameraPos; float Time; };
cbuffer PerObject : register(b1) { float4x4 World; float4x4 WorldInvTranspose; };

struct VSInput { float3 Position : POSITION; float3 Normal : NORMAL; float2 TexCoord : TEXCOORD0; };
struct VSOutput { float4 Position : SV_POSITION; float3 WorldPos : TEXCOORD0; float3 Normal : TEXCOORD1; float2 TexCoord : TEXCOORD2; };

VSOutput main(VSInput input)
{
    VSOutput output;
    float4 worldPos = mul(float4(input.Position, 1.0), World);
    output.WorldPos = worldPos.xyz;
    output.Position = mul(worldPos, ViewProjection);
    float3 normal = mul(input.Normal, (float3x3)WorldInvTranspose);
    output.Normal = dot(normal, normal) > 1e-12 ? normalize(normal) : float3(0.0, 1.0, 0.0);
    output.TexCoord = input.TexCoord;
    return output;
}
)";

        // ================================================================
        // Pixel shader (generated from graph)
        // ================================================================
        std::ostringstream ps;
        ps.imbue(std::locale::classic());
        ps << std::showpoint << std::setprecision(std::numeric_limits<float>::max_digits10);
        std::string materialName;
        for (char ch : graph.materialName)
        {
            if (ch == '/' && !materialName.empty() && materialName.back() == '*')
            {
                materialName.pop_back();
            }
            else if (ch >= ' ' && ch != '\\')
            {
                materialName.push_back(ch);
            }
        }
        ps << "// Auto-generated pixel shader from material: " << materialName << "\n\n";
        ps << "float SafeDivideComponent(float b) { return abs(b) < 1e-5 ? (b < 0.0 ? -1e-5 : 1e-5) : b; }\n";
        ps << "float4 SafeDivideDenominator(float4 b) { return float4(SafeDivideComponent(b.x), "
              "SafeDivideComponent(b.y), SafeDivideComponent(b.z), SafeDivideComponent(b.w)); }\n\n";

        ps << "float3 SafeDirection(float3 v) { return v * rsqrt(max(dot(v, v), 1e-12)); }\n";

        // Constant buffers
        ps << "cbuffer PerFrame : register(b0) { float4x4 ViewProjection; float3 CameraPos; float Time; };\n\n";

        // Texture declarations
        textureSlot = 0;
        for (uint32_t id : sortedIDs)
        {
            auto it = nodeMap.find(id);
            if (it != nodeMap.end() && it->second->type == ShaderNodeType::TextureSample)
            {
                ps << "Texture2D tex" << textureSlot << " : register(t" << textureSlot << ");\n";
                textureSlot++;
            }
        }
        if (textureSlot > 0)
        {
            ps << "SamplerState linearSampler : register(s0);\n";
        }
        ps << "\n";

        // Input struct
        ps << "struct PSInput { float4 Position : SV_POSITION; float3 WorldPos : TEXCOORD0; ";
        ps << "float3 Normal : TEXCOORD1; float2 TexCoord : TEXCOORD2; };\n\n";

        // Main function
        ps << "float4 main(PSInput input) : SV_TARGET\n{\n";

        // Emit nodes in topological order
        textureSlot = 0;
        for (uint32_t id : sortedIDs)
        {
            auto it = nodeMap.find(id);
            if (it != nodeMap.end() && id != outputNodeID)
            {
                EmitNode(*it->second, ps, textureSlot, nodeMap, inputConnections);
            }
        }

        const auto resolveOutput = [&](uint32_t pin, int arity)
        { return ResolveInputTyped(*outputNode, pin, arity, nodeMap, inputConnections); };
        // Wire output
        if (isPBR)
        {
            std::string baseColor = resolveOutput(0, 3);
            std::string metallic = resolveOutput(1, 1);
            std::string roughness = resolveOutput(2, 1);
            std::string normal = resolveOutput(3, 3);
            if (!inputConnections.contains(InputKey(outputNodeID, 3)) && SafeInputDefault(*outputNode, 3, 0) == 0.0f &&
                SafeInputDefault(*outputNode, 3, 1) == 0.0f && SafeInputDefault(*outputNode, 3, 2) == 0.0f)
            {
                normal = "input.Normal";
            }
            std::string emissive = resolveOutput(4, 3);
            std::string ao = outputNode->inputs.size() > 5 || inputConnections.contains(InputKey(outputNodeID, 5))
                                 ? resolveOutput(5, 1)
                                 : "1.0";

            ps << "\n    // PBR output\n";
            ps << "    float3 baseColor = " << baseColor << ";\n";
            ps << "    float metallic = saturate(" << metallic << ");\n";
            ps << "    float roughness = saturate(" << roughness << ");\n";
            if (normal != "input.Normal")
            {
                ps << "    input.Normal = " << normal << ";\n";
            }
            ps << "    if (dot(input.Normal, input.Normal) < 1e-12) { input.Normal = float3(0, 1, 0); }\n";
            ps << "    float3 N = normalize(input.Normal);\n";
            ps << "    float3 V = SafeDirection(CameraPos - input.WorldPos);\n";
            ps << "    float3 L = normalize(float3(0.5, 0.7, -0.5));\n";
            ps << "    float3 H = SafeDirection(V + L);\n";
            ps << "    float NdotL = max(dot(N, L), 0.0);\n";
            ps << "    float NdotV = max(dot(N, V), 0.0);\n";
            ps << "    float NdotH = max(dot(N, H), 0.0);\n";
            ps << "    float alpha = max(roughness * roughness, 0.0025);\n";
            ps << "    float alpha2 = alpha * alpha;\n";
            ps << "    float denominator = NdotH * NdotH * (alpha2 - 1.0) + 1.0;\n";
            ps << "    float D = alpha2 / max(3.14159 * denominator * denominator, 1e-4f);\n";
            ps << "    float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;\n";
            ps << "    float G = (NdotL / max(NdotL * (1.0 - k) + k, 1e-5)) * "
                  "(NdotV / max(NdotV * (1.0 - k) + k, 1e-5));\n";
            ps << "    float3 F0 = lerp(float3(0.04, 0.04, 0.04), baseColor, metallic);\n";
            ps << "    float3 F = F0 + (1.0 - F0) * pow(1.0 - saturate(dot(H, V)), 5.0);\n";
            ps << "    float3 kD = (1.0 - F) * (1.0 - metallic);\n";
            ps << "    float3 diffuse = kD * baseColor / 3.14159;\n";
            ps << "    float3 specular = D * G * F / max(4.0 * NdotL * NdotV, 1e-4f);\n";
            ps << "    float3 color = (diffuse + specular) * NdotL + baseColor * 0.03 * saturate(" << ao << ") + "
               << emissive << ";\n";
            ps << "    return float4(color, 1.0);\n";
        }
        else
        {
            std::string color = resolveOutput(0, 3);
            std::string opacity = resolveOutput(1, 1);
            ps << "\n    return float4(" << color << ", " << opacity << ");\n";
        }

        ps << "}\n";
        output.pixelShader = ps.str();
        output.success = true;
        SPARK_LOG_INFO(Spark::LogCategory::Graphics,
                       "Shader graph compiled: %zu nodes processed, %d texture slots, %s output", sortedIDs.size(),
                       output.textureSlotCount, isPBR ? "PBR" : "Unlit");
        return output;
    }

} // namespace Spark::Graphics
