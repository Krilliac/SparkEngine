/**
 * @file ObjMeshLoader.h
 * @brief Reads OBJ mesh geometry for editor level-of-detail generation.
 */
#pragma once

#include <charconv>
#include <cmath>
#include <cstdint>
#include <istream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <utility>

namespace SparkEditor
{
    // Caller owns the stream and output vectors. This synchronous, thread-independent
    // import helper allocates mesh storage and publishes only a completely valid mesh.
    inline bool LoadOBJMeshForLOD(std::istream& file, std::vector<float>& positions, std::vector<uint32_t>& indices)
    {
        positions.clear();
        indices.clear();
        std::vector<float> parsedPositions;
        std::vector<uint32_t> parsedIndices;
        std::string line;
        while (std::getline(file, line))
        {
            std::istringstream input(line);
            std::string prefix;
            input >> prefix;
            if (prefix == "v")
            {
                float x = 0.0f;
                float y = 0.0f;
                float z = 0.0f;
                if (!(input >> x >> y >> z) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
                    parsedPositions.size() / 3 >= std::numeric_limits<uint32_t>::max())
                {
                    return false;
                }
                parsedPositions.insert(parsedPositions.end(), {x, y, z});
            }
            else if (prefix == "f")
            {
                std::vector<uint32_t> face;
                std::string token;
                const auto vertexCount = static_cast<int64_t>(parsedPositions.size() / 3);
                while (input >> token)
                {
                    if (token.front() == '#')
                    {
                        break;
                    }
                    const std::string_view indexToken(
                        token.data(), token.find('/') == std::string::npos ? token.size() : token.find('/'));
                    int64_t index = 0;
                    const auto result =
                        std::from_chars(indexToken.data(), indexToken.data() + indexToken.size(), index);
                    if (result.ec != std::errc{} || result.ptr != indexToken.data() + indexToken.size() || index == 0)
                    {
                        return false;
                    }
                    index = index > 0 ? index - 1 : vertexCount + index;
                    if (index < 0 || index >= vertexCount)
                    {
                        return false;
                    }
                    face.push_back(static_cast<uint32_t>(index));
                }
                if (face.size() < 3)
                {
                    return false;
                }
                for (size_t i = 2; i < face.size(); ++i)
                {
                    parsedIndices.insert(parsedIndices.end(), {face[0], face[i - 1], face[i]});
                }
            }
        }
        if (file.bad() || parsedPositions.empty() || parsedIndices.empty())
        {
            return false;
        }
        positions = std::move(parsedPositions);
        indices = std::move(parsedIndices);
        return true;
    }
} // namespace SparkEditor
