/**
 * @file StreamingTileIO.h
 * @brief Reads streaming tiles with a 64 MiB limit per file.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <istream>
#include <vector>

namespace SparkEditor
{
    inline constexpr std::streamoff kMaxStreamingTileFileBytes = 64LL * 1024u * 1024u;

    /// Read a measured tile from the current position. Failure or a size change leaves the output unchanged.
    inline bool ReadStreamingTileBytes(std::istream& stream, std::streamoff fileSize, std::vector<uint8_t>& data)
    {
        if (!stream.good() || fileSize < 0 || fileSize > kMaxStreamingTileFileBytes)
        {
            return false;
        }

        const auto byteCount = static_cast<size_t>(fileSize);
        std::vector<uint8_t> bytes(byteCount);
        if (byteCount != 0)
        {
            stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(byteCount));
            if (stream.fail() || static_cast<size_t>(stream.gcount()) != byteCount)
            {
                return false;
            }
        }
        // A file that grew after measurement would otherwise publish only its original prefix.
        if (stream.peek() != std::char_traits<char>::eof() || stream.bad())
        {
            return false;
        }
        data.swap(bytes);
        return true;
    }
} // namespace SparkEditor
