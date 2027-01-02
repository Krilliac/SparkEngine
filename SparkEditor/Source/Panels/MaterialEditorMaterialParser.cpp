/**
 * @file MaterialEditorMaterialParser.cpp
 * @brief UI-free, bounded decoder for the editor's legacy .spkmat format.
 */
#include "MaterialEditorMaterialParser.h"
#include "MaterialEditorPanel.h"
#include "MaterialEditorParameters.h"
#include <iterator>
#include <charconv>
#include <algorithm>
#include <array>
#include <cmath>
#include <locale>
#include <set>
#include <sstream>
#include <utility>
namespace SparkEditor
{
    namespace
    {
        void Trim(std::string& text)
        {
            const auto first = text.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
            {
                text.clear();
            }
            else
            {
                text = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
            }
        }

        template <typename... Values> bool ReadValues(std::istringstream& input, Values&... values)
        {
            if (!(input >> ... >> values))
            {
                return false;
            }
            input >> std::ws;
            return input.eof();
        }

        bool ReadBool(std::istringstream& input, bool& value)
        {
            std::string token;
            if (!ReadValues(input, token) || (token != "true" && token != "false"))
            {
                return false;
            }
            value = token == "true";
            return true;
        }

        bool ReadParameter(std::istringstream& input, MaterialDefinition& material, std::set<std::string>& seen)
        {
            std::string name, type;
            if (!(input >> name >> type) || !seen.insert(name).second)
            {
                return false;
            }
            static constexpr std::array<std::pair<std::string_view, ShaderParamType>, 10> types = {
                {{"float", ShaderParamType::Float},
                 {"float2", ShaderParamType::Float2},
                 {"float3", ShaderParamType::Float3},
                 {"float4", ShaderParamType::Float4},
                 {"int", ShaderParamType::Int},
                 {"bool", ShaderParamType::Bool},
                 {"texture2d", ShaderParamType::Texture2D},
                 {"texturecube", ShaderParamType::TextureCube},
                 {"color", ShaderParamType::Color},
                 {"matrix4x4", ShaderParamType::Matrix4x4}}};
            const auto found =
                std::find_if(types.begin(), types.end(), [&](const auto& entry) { return entry.first == type; });
            if (found == types.end())
            {
                return false;
            }
            ShaderParameter* existing = material.FindParameter(name);
            ShaderParameter parameter = existing ? *existing : ShaderParameter{};
            parameter.name = name;
            if (parameter.displayName.empty())
            {
                parameter.displayName = name;
            }
            if (parameter.group.empty())
            {
                parameter.group = "Parameters";
            }
            parameter.type = found->second;
            if (parameter.type == ShaderParamType::Int)
            {
                if (!ReadValues(input, parameter.intValue))
                {
                    return false;
                }
            }
            else if (parameter.type == ShaderParamType::Bool)
            {
                if (!ReadBool(input, parameter.boolValue))
                {
                    return false;
                }
            }
            else if (parameter.type == ShaderParamType::Texture2D || parameter.type == ShaderParamType::TextureCube)
            {
                std::getline(input, parameter.texturePath);
                Trim(parameter.texturePath);
                if (parameter.texturePath.empty())
                {
                    return false;
                }
                if (parameter.texturePath == "none")
                {
                    parameter.texturePath.clear();
                }
            }
            else
            {
                const size_t count = parameter.type == ShaderParamType::Float       ? 1
                                     : parameter.type == ShaderParamType::Float2    ? 2
                                     : parameter.type == ShaderParamType::Float3    ? 3
                                     : parameter.type == ShaderParamType::Matrix4x4 ? 16
                                                                                    : 4;
                for (size_t index = 0; index < count; ++index)
                {
                    if (!(input >> parameter.floatValues[index]) || !std::isfinite(parameter.floatValues[index]))
                    {
                        return false;
                    }
                }
                input >> std::ws;
                if (!input.eof())
                {
                    return false;
                }
            }
            if (parameter.type != ShaderParamType::Float &&
                std::any_of(kPbrChannels.begin(), kPbrChannels.end(),
                            [&](const PbrChannel& channel) { return channel.name == name; }))
            {
                return false;
            }
            if (existing)
            {
                *existing = std::move(parameter);
            }
            else
            {
                material.parameters.push_back(std::move(parameter));
            }
            return true;
        }

        bool ReadTextureSlot(std::istringstream& input, MaterialDefinition& material, std::set<std::string>& seen)
        {
            std::string name, tail;
            std::string record;
            std::getline(input, record);
            Trim(record);
            // The legacy writer emits default names such as "Ambient Occlusion"
            // without quotes. Prefer the longest known name before its binding.
            for (const auto& candidate : material.textureSlots)
            {
                const size_t length = candidate.name.size();
                if (length > name.size() && record.size() > length && record.starts_with(candidate.name) &&
                    (record[length] == ' ' || record[length] == '\t'))
                {
                    name = candidate.name;
                }
            }
            if (!name.empty())
            {
                record.erase(0, name.size());
            }
            input.clear();
            input.str(record);
            if (name.empty() && !(input >> name))
            {
                return false;
            }
            int binding = 0;
            if (!(input >> binding) || binding < 0 || !seen.insert(name).second)
            {
                return false;
            }
            TextureSlot* existing = material.FindTextureSlot(name);
            TextureSlot slot = existing ? *existing : TextureSlot{};
            slot.name = name;
            slot.bindSlot = binding;
            std::getline(input, tail);
            Trim(tail);
            std::array<float, 4> coordinates{};
            for (size_t remaining = coordinates.size(); remaining > 0; --remaining)
            {
                const auto separator = tail.find_last_of(" \t");
                if (separator == std::string::npos)
                {
                    return false;
                }
                std::istringstream value(tail.substr(separator + 1));
                value.imbue(std::locale::classic());
                if (!ReadValues(value, coordinates[remaining - 1]) || !std::isfinite(coordinates[remaining - 1]))
                {
                    return false;
                }
                tail.resize(separator);
                Trim(tail);
            }
            if (tail.empty())
            {
                return false;
            }
            slot.texturePath = tail == "none" ? "" : tail;
            slot.isAssigned = !slot.texturePath.empty();
            slot.tilingU = coordinates[0];
            slot.tilingV = coordinates[1];
            slot.offsetU = coordinates[2];
            slot.offsetV = coordinates[3];
            if (existing)
            {
                *existing = std::move(slot);
            }
            else
            {
                material.textureSlots.push_back(std::move(slot));
            }
            return true;
        }

        bool ReadTextureSampling(std::istringstream& input, MaterialDefinition& material, std::set<std::string>& seen)
        {
            std::string record;
            std::getline(input, record);
            Trim(record);
            std::array<int, 3> values{};
            for (std::size_t remaining = values.size(); remaining > 0; --remaining)
            {
                const auto separator = record.find_last_of(" \t");
                if (separator == std::string::npos)
                {
                    return false;
                }
                std::istringstream value(record.substr(separator + 1));
                value.imbue(std::locale::classic());
                if (!ReadValues(value, values[remaining - 1]) || values[remaining - 1] < 0 || values[remaining - 1] > 3)
                {
                    return false;
                }
                record.resize(separator);
                Trim(record);
            }
            auto* slot = material.FindTextureSlot(record);
            if (slot == nullptr || !seen.insert(record).second)
            {
                return false;
            }
            slot->filter = static_cast<TextureSlot::FilterMode>(values[0]);
            slot->wrapU = static_cast<TextureSlot::WrapMode>(values[1]);
            slot->wrapV = static_cast<TextureSlot::WrapMode>(values[2]);
            return true;
        }

        bool ReadMaterial(std::istream& file, MaterialDefinition& material)
        {
            bool hasName = false, hasShader = false;
            std::set<std::string> parameters, textures, sampling, fields;
            std::string line;
            while (std::getline(file, line))
            {
                Trim(line);
                if (line.empty() || line.front() == '#')
                {
                    continue;
                }
                std::istringstream input(line);
                input.imbue(std::locale::classic());
                std::string key;
                input >> key;
                if (key == "param")
                {
                    if (!ReadParameter(input, material, parameters))
                    {
                        return false;
                    }
                    continue;
                }
                if (key == "texture_slot")
                {
                    if (!ReadTextureSlot(input, material, textures))
                    {
                        return false;
                    }
                    continue;
                }
                if (key == "texture_sampling")
                {
                    if (!ReadTextureSampling(input, material, sampling))
                    {
                        return false;
                    }
                    continue;
                }
                if (!fields.insert(key).second)
                {
                    return false;
                }
                if (key == "name:" || key == "shader:")
                {
                    auto& text = key == "name:" ? material.name : material.shaderPath;
                    std::getline(input, text);
                    Trim(text);
                    if (text.empty())
                    {
                        return false;
                    }
                    (key == "name:" ? hasName : hasShader) = true;
                }
                else if (key == "blend_mode" || key == "cull_mode")
                {
                    int value = 0;
                    if (!ReadValues(input, value) || value < 0 || value > (key == "blend_mode" ? 4 : 2))
                    {
                        return false;
                    }
                    if (key == "blend_mode")
                    {
                        material.renderState.blendMode = static_cast<MaterialRenderState::BlendMode>(value);
                    }
                    else
                    {
                        material.renderState.cullMode = static_cast<MaterialRenderState::CullMode>(value);
                    }
                }
                else if (key == "depth_write" || key == "depth_test" || key == "cast_shadows" ||
                         key == "receive_shadows")
                {
                    bool value = false;
                    if (!ReadBool(input, value))
                    {
                        return false;
                    }
                    if (key == "depth_write")
                    {
                        material.renderState.depthWrite = value;
                    }
                    else if (key == "depth_test")
                    {
                        material.renderState.depthTest = value;
                    }
                    else if (key == "cast_shadows")
                    {
                        material.renderState.castShadows = value;
                    }
                    else
                    {
                        material.renderState.receiveShadows = value;
                    }
                }
                else if (key == "alpha_clip")
                {
                    if (!ReadValues(input, material.renderState.alphaClipThreshold) ||
                        !std::isfinite(material.renderState.alphaClipThreshold))
                    {
                        return false;
                    }
                }
                else if (key == "render_queue")
                {
                    if (!ReadValues(input, material.renderState.renderQueue))
                    {
                        return false;
                    }
                }
                else
                {
                    return false;
                }
            }
            return file.eof() && hasName && hasShader;
        }
    } // namespace

    bool ParseMaterialText(std::string_view text, MaterialDefinition& material)
    {
        if (text.size() > kMaxMaterialTextBytes || text.find('\0') != std::string_view::npos)
        {
            return false;
        }
        MaterialDefinition parsed;
        parsed.filePath = material.filePath;
        InitializeStandardPBRParameters(parsed);
        std::istringstream input{std::string(text)};
        input.imbue(std::locale::classic());
        if (!ReadMaterial(input, parsed) || !ValidatePbrParameters(ExtractPbrParameters(parsed)) ||
            parsed.renderState.alphaClipThreshold < 0.0f || parsed.renderState.alphaClipThreshold > 1.0f)
        {
            return false;
        }
        material = std::move(parsed);
        return true;
    }
    bool SerializeMaterialText(const MaterialDefinition& material, std::string& text)
    {
        const auto singleLine = [](std::string_view value)
        { return value.find_first_of("\r\n") == std::string_view::npos && value.find('\0') == std::string_view::npos; };
        if (!singleLine(material.name) || !singleLine(material.shaderPath) ||
            !ValidatePbrParameters(ExtractPbrParameters(material)))
        {
            return false;
        }
        for (const auto& parameter : material.parameters)
        {
            if (!singleLine(parameter.name) || parameter.name.empty() ||
                parameter.name.find_first_of(" \t") != std::string::npos || !singleLine(parameter.texturePath))
            {
                return false;
            }
        }
        for (const auto& slot : material.textureSlots)
        {
            if (!singleLine(slot.name) || !singleLine(slot.texturePath))
            {
                return false;
            }
        }
        std::ostringstream output;
        output.imbue(std::locale::classic());
        // Use the shortest round-trippable decimal. Fixed precision adds noise to
        // authored values such as 0.1 or loses bits on finely adjusted sliders.
        const auto writeFloat = [&](float value)
        {
            char digits[48];
            const auto [end, error] = std::to_chars(std::begin(digits), std::end(digits), value);
            if (error != std::errc{} || !std::isfinite(value))
            {
                output.setstate(std::ios::failbit);
                return;
            }
            output.put(' ');
            output.write(digits, end - digits);
        };
        output << "# SparkEngine Material\n";
        output << "name: " << material.name << "\n";
        output << "shader: " << material.shaderPath << "\n";
        output << "\n";

        // Write parameters
        output << "# Parameters\n";
        for (const auto& param : material.parameters)
        {
            output << "param " << param.name << " ";
            const auto writeValues = [&](const char* type, std::size_t count)
            {
                output << type;
                for (std::size_t i = 0; i < count; ++i)
                {
                    writeFloat(param.floatValues[i]);
                }
                output << "\n";
            };
            switch (param.type)
            {
            case ShaderParamType::Float:
                writeValues("float", 1);
                break;
            case ShaderParamType::Float2:
                writeValues("float2", 2);
                break;
            case ShaderParamType::Float3:
                writeValues("float3", 3);
                break;
            case ShaderParamType::Float4:
                writeValues("float4", 4);
                break;
            case ShaderParamType::Color:
                writeValues("color", 4);
                break;
            case ShaderParamType::Int:
                output << "int " << param.intValue << "\n";
                break;
            case ShaderParamType::Bool:
                output << "bool " << (param.boolValue ? "true" : "false") << "\n";
                break;
            case ShaderParamType::Texture2D:
                output << "texture2d " << (param.texturePath.empty() ? "none" : param.texturePath) << "\n";
                break;
            case ShaderParamType::TextureCube:
                output << "texturecube " << (param.texturePath.empty() ? "none" : param.texturePath) << "\n";
                break;
            case ShaderParamType::Matrix4x4:
                writeValues("matrix4x4", 16);
                break;
            }
        }
        output << "\n";

        // The reader seeds known slots from the standard schema. Some (e.g. Metallic)
        // default to bilinear, while new custom slots start with TextureSlot defaults.
        MaterialDefinition defaults;
        InitializeStandardPBRParameters(defaults);
        const TextureSlot customDefault;
        output << "# Texture Slots\n";
        for (const auto& slot : material.textureSlots)
        {
            output << "texture_slot " << slot.name << " " << slot.bindSlot << " "
                   << (slot.texturePath.empty() ? "none" : slot.texturePath);
            writeFloat(slot.tilingU);
            writeFloat(slot.tilingV);
            writeFloat(slot.offsetU);
            writeFloat(slot.offsetV);
            output << "\n";
            // Keep default materials readable by older editors.
            const auto* standard = defaults.FindTextureSlot(slot.name);
            const auto& baseline = standard ? *standard : customDefault;
            if (slot.filter != baseline.filter || slot.wrapU != baseline.wrapU || slot.wrapV != baseline.wrapV)
            {
                output << "texture_sampling " << slot.name << " " << static_cast<int>(slot.filter) << " "
                       << static_cast<int>(slot.wrapU) << " " << static_cast<int>(slot.wrapV) << "\n";
            }
        }
        output << "\n";

        // Write render state
        output << "# Render State\n";
        output << "blend_mode " << static_cast<int>(material.renderState.blendMode) << "\n";
        output << "cull_mode " << static_cast<int>(material.renderState.cullMode) << "\n";
        output << "depth_write " << (material.renderState.depthWrite ? "true" : "false") << "\n";
        output << "depth_test " << (material.renderState.depthTest ? "true" : "false") << "\n";
        output << "cast_shadows " << (material.renderState.castShadows ? "true" : "false") << "\n";
        output << "receive_shadows " << (material.renderState.receiveShadows ? "true" : "false") << "\n";
        output << "alpha_clip";
        writeFloat(material.renderState.alphaClipThreshold);
        output << "\n";
        output << "render_queue " << material.renderState.renderQueue << "\n";

        std::string encoded = output.str();
        MaterialDefinition decoded;
        if (!output.good() || !ParseMaterialText(encoded, decoded) || decoded.name != material.name ||
            decoded.shaderPath != material.shaderPath)
        {
            return false;
        }
        // Decoding can add omitted defaults. Guard names and texture paths against trimming or sentinel loss.
        for (const auto& parameter : material.parameters)
        {
            const auto* roundTrip = decoded.FindParameter(parameter.name);
            if (roundTrip == nullptr || roundTrip->type != parameter.type ||
                roundTrip->texturePath != parameter.texturePath)
            {
                return false;
            }
        }
        for (const auto& slot : material.textureSlots)
        {
            const auto* roundTrip = decoded.FindTextureSlot(slot.name);
            if (roundTrip == nullptr || roundTrip->texturePath != slot.texturePath ||
                roundTrip->bindSlot != slot.bindSlot || roundTrip->filter != slot.filter ||
                roundTrip->wrapU != slot.wrapU || roundTrip->wrapV != slot.wrapV ||
                roundTrip->tilingU != slot.tilingU || roundTrip->tilingV != slot.tilingV ||
                roundTrip->offsetU != slot.offsetU || roundTrip->offsetV != slot.offsetV)
            {
                return false;
            }
        }
        text = std::move(encoded);
        return true;
    }
} // namespace SparkEditor
