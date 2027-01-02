/// @file TerrafrontContentRoot.h
/// Check the actual TerraFront assets selected from a foreign working directory.
#pragma once

#include "../TestFramework.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace SparkTestFixtures
{
    inline void CheckTerrafrontRoot(const std::filesystem::path& source, const std::filesystem::path& staged,
                                    const std::filesystem::path& actual, const std::string& utf8)
    {
        namespace fs = std::filesystem;
        // The executable's staged tree has priority only when its discovery markers are present.
        // Keep this expectation independent of the production root finder and validate what it chose.
        const auto hasAssets = [](const fs::path& root)
        {
            return fs::is_directory(root / "Assets/Models/MMOFPS") &&
                   fs::is_regular_file(root / "Assets/Scenes/MMOFPS/cindral_wastes.scene") &&
                   fs::is_regular_file(root / "Assets/MMOFPS/Data/factions.json");
        };
        const auto flat = staged.parent_path();
        const auto expected = fs::canonical(hasAssets(staged) ? staged : (hasAssets(flat) ? flat : source));
        const bool packaged = expected != fs::canonical(source);
        EXPECT_EQ(fs::canonical(actual), expected);
        EXPECT_EQ(fs::canonical(fs::u8path(utf8)), expected);

        // The discovery markers alone cannot establish that the staged scenes, data and
        // geometry are real. Require nonempty source content and a byte-identical copy.
        constexpr const char* assets[] = {"Assets/Scenes/MMOFPS/cindral_wastes.scene",
                                          "Assets/Scenes/MMOFPS/sanctuary_haven.scene",
                                          "Assets/Scenes/MMOFPS/veyra_highlands.scene",
                                          "Assets/Models/MMOFPS/buildings/barracks.obj",
                                          "Assets/MMOFPS/Data/classes.json",
                                          "Assets/MMOFPS/Data/continents.json",
                                          "Assets/MMOFPS/Data/decor.json",
                                          "Assets/MMOFPS/Data/deployables.json",
                                          "Assets/MMOFPS/Data/factions.json",
                                          "Assets/MMOFPS/Data/presentation.json",
                                          "Assets/MMOFPS/Data/regions.json",
                                          "Assets/MMOFPS/Data/regions_highlands.json",
                                          "Assets/MMOFPS/Data/suits.json",
                                          "Assets/MMOFPS/Data/vehicles.json",
                                          "Assets/MMOFPS/Data/weapons.json"};
        for (const auto* asset : assets)
        {
            const auto reference = source / asset;
            const auto selected = actual / asset;
            ASSERT_TRUE(fs::is_regular_file(reference));
            ASSERT_TRUE(fs::is_regular_file(selected));
            ASSERT_TRUE(fs::file_size(reference) > 0);
            EXPECT_EQ(fs::file_size(selected), fs::file_size(reference));
            if (packaged)
            {
                std::ifstream original(reference, std::ios::binary);
                std::ifstream copy(selected, std::ios::binary);
                ASSERT_TRUE(original.is_open() && copy.is_open());
                using Bytes = std::istreambuf_iterator<char>;
                EXPECT_TRUE(std::equal(Bytes(original), Bytes{}, Bytes(copy), Bytes{}));
            }
        }
    }
} // namespace SparkTestFixtures
