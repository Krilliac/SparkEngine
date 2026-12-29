/**
 * @file ShaderGraphCompiler.cpp
 * @brief Node graph to HLSL compilation — topological traversal + code emission
 */

#include "ShaderGraphCompiler.h"
#include "../../Utils/ContainerUtils.h"
#include "../../Utils/LogMacros.h"
#include <algorithm>
#include <iomanip>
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
                    return "float2(" + expr + ", " + expr + ")";
                return "(" + expr + ").xy";
            }
            if (toArity == 3)
            {
                if (fromArity == 1)
                    return "float3(" + expr + ", " + expr + ", " + expr + ")";
                if (fromArity == 2)
                    return "float3(" + expr + ", 0.0)";
                return "(" + expr + ").xyz";
            }
            // toArity == 4
            if (fromArity == 1)
                return "float4(" + expr + ", " + expr + ", " + expr + ", " + expr + ")";
            if (fromArity == 2)
                return "float4(" + expr + ", 0.0, 1.0)";
            return "float4(" + expr + ", 1.0)";
        }

        std::string FormatDefaultLiteral(const ShaderNode& node, uint32_t inputIndex, int targetArity)
        {
            std::ostringstream ss;
            ss << std::fixed << std::setprecision(4);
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

        std::vector<uint32_t> TopologicalSortChecked(const ShaderGraphInput& graph, uint32_t outputNodeID,
                                                     bool& outHasCycle)
        {
            outHasCycle = false;
            // Explicit DFS stack keeps deep material graphs off the native call stack.
            std::unordered_map<uint32_t, int> visitState;
            std::unordered_map<uint32_t, std::vector<uint32_t>> dependencies;
            for (const auto& connection : graph.connections)
            {
                dependencies[connection.toNodeID].push_back(connection.fromNodeID);
            }
            std::vector<uint32_t> order;
            std::vector<std::pair<uint32_t, size_t>> stack;
            stack.emplace_back(outputNodeID, 0);
            visitState[outputNodeID] = 1;
            while (!stack.empty())
            {
                auto& [current, nextDependency] = stack.back();
                const auto& inputs = dependencies[current];
                if (nextDependency < inputs.size())
                {
                    const uint32_t dependency = inputs[nextDependency++];
                    const int depState = visitState[dependency];
                    if (depState == 1)
                    {
                        outHasCycle = true;
                        return {};
                    }
                    if (depState == 0)
                    {
                        visitState[dependency] = 1;
                        stack.emplace_back(dependency, 0);
                    }
                }
                else
                {
                    visitState[current] = 2;
                    order.push_back(current);
                    stack.pop_back();
                }
            }
            return order;
        }
    } // namespace

    std::string ShaderGraphCompiler::VarName(uint32_t nodeID, uint32_t socketIndex)
    {
        return "node" + std::to_string(nodeID) + "_out" + std::to_string(socketIndex);
    }

    const ShaderConnection* ShaderGraphCompiler::FindConnectionToInput(const ShaderGraphInput& graph, uint32_t nodeID,
                                                                       uint32_t socketIndex)
    {
        for (const auto& conn : graph.connections)
        {
            if (conn.toNodeID == nodeID && conn.toSocketIndex == socketIndex)
                return &conn;
        }
        return nullptr;
    }

    std::string ShaderGraphCompiler::ResolveInput(const ShaderNode& node, uint32_t inputIndex,
                                                  const ShaderGraphInput& graph)
    {
        return ResolveInputTyped(node, inputIndex, graph, 4);
    }

    std::string ShaderGraphCompiler::ResolveInputTyped(const ShaderNode& node, uint32_t inputIndex,
                                                       const ShaderGraphInput& graph, int targetArity)
    {
        auto* conn = FindConnectionToInput(graph, node.id, inputIndex);
        if (conn)
        {
            int fromArity = 4;
            for (const auto& candidate : graph.nodes)
            {
                if (candidate.id == conn->fromNodeID)
                {
                    fromArity = OutputArity(candidate.type);
                    break;
                }
            }
            return CoerceArity(VarName(conn->fromNodeID, conn->fromSocketIndex), fromArity, targetArity);
        }

        return FormatDefaultLiteral(node, inputIndex, targetArity);
    }

    std::vector<uint32_t> ShaderGraphCompiler::TopologicalSort(const ShaderGraphInput& graph, uint32_t outputNodeID)
    {
        bool hasCycle = false;
        return TopologicalSortChecked(graph, outputNodeID, hasCycle);
    }

    void ShaderGraphCompiler::EmitNode(const ShaderNode& node, std::ostringstream& code, int& textureSlot,
                                       const std::unordered_map<uint32_t, const ShaderNode*>& nodeMap,
                                       const std::unordered_map<uint64_t, const ShaderConnection*>& inputConnections)
    {
        auto resolveTyped = [&](uint32_t inputIdx, int targetArity) -> std::string
        {
            const auto connection = inputConnections.find((uint64_t{node.id} << 32) | inputIdx);
            if (connection != inputConnections.end())
            {
                const auto* conn = connection->second;
                int fromArity = 4;
                auto it = nodeMap.find(conn->fromNodeID);
                if (it != nodeMap.end())
                {
                    fromArity = OutputArity(it->second->type);
                }
                return CoerceArity(VarName(conn->fromNodeID, conn->fromSocketIndex), fromArity, targetArity);
            }
            return FormatDefaultLiteral(node, inputIdx, targetArity);
        };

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
            code << "    float3 " << out0 << " = normalize(CameraPos - input.WorldPos);\n";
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
            code << "    float4 " << out0 << " = float4(normalize(" << resolveTyped(0, 3) << "), 0.0);\n";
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
                 << " = pow(1.0 - saturate(dot(normalize(input.Normal), normalize(CameraPos - "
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
        SPARK_LOG_INFO(Spark::LogCategory::Graphics, "Compiling shader graph '%s' (%zu nodes, %zu connections)",
                       graph.materialName.c_str(), graph.nodes.size(), graph.connections.size());
        ShaderGraphOutput output;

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

        // Find the output node data
        const ShaderNode* outputNode = nullptr;
        std::unordered_map<uint32_t, const ShaderNode*> nodeMap;
        for (const auto& node : graph.nodes)
        {
            nodeMap[node.id] = &node;
            if (node.id == outputNodeID)
                outputNode = &node;
        }
        if (!outputNode)
        {
            output.errors.push_back("Output node ID not found in node list");
            return output;
        }

        std::unordered_map<uint64_t, const ShaderConnection*> inputConnections;
        inputConnections.reserve(graph.connections.size());
        for (const auto& connection : graph.connections)
        {
            inputConnections.try_emplace((uint64_t{connection.toNodeID} << 32) | connection.toSocketIndex, &connection);
        }

        // DFS post-order topological sort with cycle detection
        bool hasCycle = false;
        auto sortedIDs = TopologicalSortChecked(graph, outputNodeID, hasCycle);
        if (hasCycle)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Graphics, "Cycle detected in shader graph '%s'",
                            graph.materialName.c_str());
            output.errors.push_back("Cycle detected in shader graph");
            return output;
        }

        // Count texture slots needed
        int textureSlot = 0;
        for (uint32_t id : sortedIDs)
        {
            auto it = nodeMap.find(id);
            if (it != nodeMap.end() && it->second->type == ShaderNodeType::TextureSample)
                output.textureSlotCount++;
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
    output.Normal = normalize(mul(input.Normal, (float3x3)WorldInvTranspose));
    output.TexCoord = input.TexCoord;
    return output;
}
)";

        // ================================================================
        // Pixel shader (generated from graph)
        // ================================================================
        std::ostringstream ps;
        std::string materialName;
        for (char ch : graph.materialName)
        {
            if (ch == '/' && !materialName.empty() && materialName.back() == '*')
            {
                materialName.pop_back();
            }
            else if (ch != '\r' && ch != '\n' && ch != '\\')
            {
                materialName.push_back(ch);
            }
        }
        ps << "// Auto-generated pixel shader from material: " << materialName << "\n\n";
        ps << "float SafeDivideComponent(float b) { return abs(b) < 1e-5 ? (b < 0.0 ? -1e-5 : 1e-5) : b; }\n";
        ps << "float4 SafeDivideDenominator(float4 b) { return float4(SafeDivideComponent(b.x), "
              "SafeDivideComponent(b.y), SafeDivideComponent(b.z), SafeDivideComponent(b.w)); }\n\n";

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
            ps << "SamplerState linearSampler : register(s0);\n";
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
                EmitNode(*it->second, ps, textureSlot, nodeMap, inputConnections);
        }

        // Wire output
        if (isPBR)
        {
            std::string baseColor = ResolveInputTyped(*outputNode, 0, graph, 3);
            std::string metallic = ResolveInputTyped(*outputNode, 1, graph, 1);
            std::string roughness = ResolveInputTyped(*outputNode, 2, graph, 1);
            std::string normal = ResolveInputTyped(*outputNode, 3, graph, 3);
            if (!FindConnectionToInput(graph, outputNode->id, 3) && SafeInputDefault(*outputNode, 3, 0) == 0.0f &&
                SafeInputDefault(*outputNode, 3, 1) == 0.0f && SafeInputDefault(*outputNode, 3, 2) == 0.0f)
            {
                normal = "input.Normal";
            }
            std::string emissive = ResolveInputTyped(*outputNode, 4, graph, 3);
            std::string ao = outputNode->inputs.size() > 5 || FindConnectionToInput(graph, outputNode->id, 5)
                                 ? ResolveInputTyped(*outputNode, 5, graph, 1)
                                 : "1.0";

            ps << "\n    // PBR output\n";
            ps << "    float3 baseColor = " << baseColor << ";\n";
            ps << "    float metallic = " << metallic << ";\n";
            ps << "    float roughness = " << roughness << ";\n";
            ps << "    float3 N = normalize(" << normal << ");\n";
            ps << "    float3 V = normalize(CameraPos - input.WorldPos);\n";
            ps << "    float3 L = normalize(float3(0.5, 0.7, -0.5));\n";
            ps << "    float3 H = normalize(V + L);\n";
            ps << "    float NdotL = max(dot(N, L), 0.0);\n";
            ps << "    float NdotV = max(dot(N, V), 0.0);\n";
            ps << "    float NdotH = max(dot(N, H), 0.0);\n";
            ps << "    float alpha = max(roughness * roughness, 0.0025);\n";
            ps << "    float alpha2 = alpha * alpha;\n";
            ps << "    float denominator = NdotH * NdotH * (alpha2 - 1.0) + 1.0;\n";
            ps << "    float D = alpha2 / max(3.14159 * denominator * denominator, 1e-7);\n";
            ps << "    float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;\n";
            ps << "    float G = (NdotL / max(NdotL * (1.0 - k) + k, 1e-5)) * "
                  "(NdotV / max(NdotV * (1.0 - k) + k, 1e-5));\n";
            ps << "    float3 F0 = lerp(float3(0.04, 0.04, 0.04), baseColor, metallic);\n";
            ps << "    float3 F = F0 + (1.0 - F0) * pow(1.0 - max(dot(H, V), 0.0), 5.0);\n";
            ps << "    float3 kD = (1.0 - F) * (1.0 - metallic);\n";
            ps << "    float3 diffuse = kD * baseColor / 3.14159;\n";
            ps << "    float3 specular = D * G * F / max(4.0 * NdotL * NdotV, 1e-5);\n";
            ps << "    float3 color = (diffuse + specular) * NdotL + baseColor * 0.03 * saturate(" << ao << ") + "
               << emissive << ";\n";
            ps << "    return float4(color, 1.0);\n";
        }
        else
        {
            std::string color = ResolveInputTyped(*outputNode, 0, graph, 3);
            std::string opacity = ResolveInputTyped(*outputNode, 1, graph, 1);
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
