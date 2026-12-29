/**
 * @file TextureBC7Decoder.h
 * @brief Private allocation-free BC7 decoder for all eight block modes.
 *
 * Partition and anchor data adapted from bcdec v0.985 by Sergii Kudlai.
 * https://github.com/iOrange/bcdec/blob/master/bcdec.h
 *
 * MIT License
 * Copyright (c) 2022 Sergii Kudlai
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to do
 * so, subject to the following conditions:
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#pragma once

#include <algorithm>
#include <cstdint>

namespace Spark::Graphics::Detail
{
    // Bits 0..31 hold the two-bit subset numbers. Bits 32..47 identify anchors.
    inline constexpr uint64_t kBC7Partitions[2][64] = {
        {
            0x800150505050ull, 0x800140404040ull, 0x800154545454ull, 0x800154505040ull, 0x800150404000ull,
            0x800155545450ull, 0x800155545040ull, 0x800154504000ull, 0x800150400000ull, 0x800155555450ull,
            0x800155544000ull, 0x800154400000ull, 0x800155555440ull, 0x800155550000ull, 0x800155555500ull,
            0x800155000000ull, 0x800155150100ull, 0x000500004054ull, 0x010115010000ull, 0x000500405054ull,
            0x000500004050ull, 0x010115050100ull, 0x010105010000ull, 0x800140505054ull, 0x000500404050ull,
            0x010105010100ull, 0x000514141414ull, 0x000505141450ull, 0x010101155440ull, 0x010100555500ull,
            0x000515014054ull, 0x000505414150ull, 0x800144444444ull, 0x800155005500ull, 0x004111441144ull,
            0x010105055050ull, 0x000505500550ull, 0x010111114444ull, 0x800141144114ull, 0x800144111144ull,
            0x000515055054ull, 0x010101055040ull, 0x000505041050ull, 0x000505455150ull, 0x000514414114ull,
            0x800150050550ull, 0x800141411414ull, 0x004100141400ull, 0x004100041504ull, 0x000500105410ull,
            0x004110541000ull, 0x010104150400ull, 0x800150410514ull, 0x800141051450ull, 0x000505415014ull,
            0x000514054150ull, 0x800141050514ull, 0x800141505014ull, 0x800140011554ull, 0x800154150140ull,
            0x800150505500ull, 0x000500555050ull, 0x000515151010ull, 0x800154540404ull,
        },
        {
            0x8009aa685050ull, 0x01096a5a5040ull, 0x81015a5a4200ull, 0x80095450a0a8ull, 0x8101a5a50000ull,
            0x8009a0a05050ull, 0x80095555a0a0ull, 0x81015a5a5050ull, 0x8101aa550000ull, 0x8101aa555500ull,
            0x8041aaaa5500ull, 0x804190909090ull, 0x804194949494ull, 0x8021a4a4a4a4ull, 0x8009a9a59450ull,
            0x01092a0a4250ull, 0x8009a5945040ull, 0x01090a425054ull, 0x8101a5a5a500ull, 0x800955a0a0a0ull,
            0x8009a8a85454ull, 0x01096a6a4040ull, 0x8041a4a45000ull, 0x05011a1a0500ull, 0x00290050a4a4ull,
            0x8101aaa59090ull, 0x014114696914ull, 0x044169691400ull, 0x8101a08585a0ull, 0x8021aa821414ull,
            0x840150a4a450ull, 0x81016a5a0200ull, 0x8101a9a58000ull, 0x80095090a0a8ull, 0x8009a8a09050ull,
            0x042124242424ull, 0x044100aa5500ull, 0x050124924924ull, 0x030124499224ull, 0x840150a50a50ull,
            0x8041500aa550ull, 0x8009aaaa4444ull, 0x810166660000ull, 0x8021a5a0a5a0ull, 0x800950a050a0ull,
            0x804169286928ull, 0x804144aaaa44ull, 0x810166666600ull, 0x8009aa444444ull, 0x800954a854a8ull,
            0x802195809580ull, 0x802196969600ull, 0x8021a85454a8ull, 0x810180959580ull, 0x8021aa141414ull,
            0x840196960000ull, 0x8021aaaa1414ull, 0x8401a05050a0ull, 0x8101a0a5a5a0ull, 0xa00196000000ull,
            0x800940804080ull, 0x9001a9a8a9a8ull, 0x8009aaaaaa44ull, 0x01092a4a5254ull,
        }};

    /**
     * Decode a caller-owned 16-byte block into a caller-owned 64-byte RGBA block.
     * Reentrant on any thread. Uses bounded stack storage, byte loads and scalar
     * interpolation only, with no allocations or alignment assumptions.
     * Reserved mode selectors return false. Inputs must address the full blocks.
     */
    inline bool DecodeBC7(const uint8_t* block, uint8_t* pixels)
    {
        unsigned position = 0;
        bool valid = true;
        const auto readBits = [&](unsigned count)
        {
            unsigned value = 0;
            if (count > 8 || position + count > 128)
            {
                valid = false;
                return value;
            }
            for (unsigned bit = 0; bit < count; ++bit, ++position)
            {
                value |= ((block[position / 8] >> (position % 8)) & 1u) << bit;
            }
            return value;
        };

        unsigned mode = 0;
        while (mode < 8 && readBits(1) == 0)
        {
            ++mode;
        }
        if (mode == 8)
        {
            return false;
        }

        constexpr unsigned colorBits[] = {4, 6, 5, 7, 5, 7, 7, 5};
        constexpr unsigned alphaBits[] = {0, 0, 0, 0, 6, 8, 7, 5};
        constexpr unsigned pbitModes = 0xcb;
        const bool hasPbits = ((pbitModes >> mode) & 1u) != 0;
        const unsigned subsets = mode == 0 || mode == 2 ? 3 : (mode <= 3 || mode == 7 ? 2 : 1);
        const unsigned partition = subsets > 1 ? readBits(mode == 0 ? 4 : 6) : 0;
        const unsigned rotation = mode == 4 || mode == 5 ? readBits(2) : 0;
        const unsigned indexSelection = mode == 4 ? readBits(1) : 0;
        const unsigned endpointCount = subsets * 2;
        unsigned endpoints[6][4]{};
        for (unsigned channel = 0; channel < 3; ++channel)
        {
            for (unsigned endpoint = 0; endpoint < endpointCount; ++endpoint)
            {
                endpoints[endpoint][channel] = readBits(colorBits[mode]);
            }
        }
        if (alphaBits[mode] > 0)
        {
            for (unsigned endpoint = 0; endpoint < endpointCount; ++endpoint)
            {
                endpoints[endpoint][3] = readBits(alphaBits[mode]);
            }
        }

        if (hasPbits)
        {
            unsigned sharedPbits[3]{};
            if (mode == 1)
            {
                for (unsigned subset = 0; subset < subsets; ++subset)
                {
                    sharedPbits[subset] = readBits(1);
                }
            }
            for (unsigned endpoint = 0; endpoint < endpointCount; ++endpoint)
            {
                const unsigned pbit = mode == 1 ? sharedPbits[endpoint / 2] : readBits(1);
                for (unsigned channel = 0; channel < 4; ++channel)
                {
                    endpoints[endpoint][channel] = (endpoints[endpoint][channel] << 1) | pbit;
                }
            }
        }
        for (unsigned endpoint = 0; endpoint < endpointCount; ++endpoint)
        {
            for (unsigned channel = 0; channel < 4; ++channel)
            {
                const unsigned bits = (channel == 3 ? alphaBits[mode] : colorBits[mode]) + unsigned(hasPbits);
                if (channel == 3 && alphaBits[mode] == 0)
                {
                    endpoints[endpoint][channel] = 255;
                    continue;
                }
                const unsigned expanded = endpoints[endpoint][channel] << (8 - bits);
                endpoints[endpoint][channel] = expanded | (expanded >> bits);
            }
        }

        constexpr unsigned weights2[] = {0, 21, 43, 64};
        constexpr unsigned weights3[] = {0, 9, 18, 27, 37, 46, 55, 64};
        constexpr unsigned weights4[] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
        const unsigned primaryBits = mode <= 1 ? 3 : (mode == 6 ? 4 : 2);
        const unsigned secondaryBits = mode == 4 ? 3 : (mode == 5 ? 2 : 0);
        const unsigned* primaryWeights = primaryBits == 2 ? weights2 : (primaryBits == 3 ? weights3 : weights4);
        const unsigned* secondaryWeights = secondaryBits == 2 ? weights2 : weights3;
        const uint64_t layout = subsets == 1 ? (uint64_t{1} << 32) : kBC7Partitions[subsets - 2][partition];
        unsigned indices[16]{};
        for (unsigned texel = 0; texel < 16; ++texel)
        {
            const unsigned anchor = unsigned((layout >> (32 + texel)) & 1u);
            indices[texel] = readBits(primaryBits - anchor);
        }
        for (unsigned texel = 0; texel < 16; ++texel)
        {
            const unsigned subset = unsigned((layout >> (2 * texel)) & 3u);
            const unsigned primaryWeight = primaryWeights[indices[texel]];
            const unsigned secondaryWeight =
                secondaryBits ? secondaryWeights[readBits(secondaryBits - unsigned(texel == 0))] : primaryWeight;
            for (unsigned channel = 0; channel < 4; ++channel)
            {
                const bool useSecondary = secondaryBits && ((channel == 3) != (indexSelection != 0));
                const unsigned weight = useSecondary ? secondaryWeight : primaryWeight;
                pixels[texel * 4 + channel] = static_cast<uint8_t>(((64 - weight) * endpoints[subset * 2][channel] +
                                                                    weight * endpoints[subset * 2 + 1][channel] + 32) >>
                                                                   6);
            }
            if (rotation > 0)
            {
                std::swap(pixels[texel * 4 + rotation - 1], pixels[texel * 4 + 3]);
            }
        }
        return valid && position == 128;
    }
} // namespace Spark::Graphics::Detail
