/// @file MaterialAuthoring.h
/// Headless material library rules. Pure, allocation-free and safe on any thread. Inputs are borrowed.
#pragma once

#include "MaterialEditorPanel.h"
#include "SparkUI/TextFilter.h"
#include "Utils/FileUtils.h"
#include "Utils/SaveFileDurability.h"
#include <string_view>

namespace SparkEditor
{
    /// A new material's name doubles as its file stem and its ImGui label.
    /// Imported display names are independent of their file paths and need not follow these rules.
    [[nodiscard]] inline const char* MaterialNameError(std::string_view name) noexcept
    {
        if (name.empty() || name.front() == ' ' || name.back() == ' ' || name.back() == '.')
        {
            return "Enter a name without outer spaces or a final period.";
        }
        if (!Spark::FileUtils::IsValidUtf8(name) || Spark::SaveFileDurability::HasControlOrNullChars(name))
        {
            return "Use printable UTF-8 text.";
        }
        if (name.find_first_of("/\\:*?\"<>|") != std::string_view::npos || name.contains("##"))
        {
            return "Use a file name without path separators, reserved punctuation or ##.";
        }
        if (Spark::SaveFileDurability::IsWindowsReservedDeviceName(name))
        {
            return "This name is reserved by Windows.";
        }
        if (name.size() > 255 - std::string_view(".spkmat").size())
        {
            return "The material file name exceeds 255 UTF-8 bytes.";
        }
        return nullptr;
    }

    /// Each word may match a different column. All words must match the same row.
    [[nodiscard]] inline bool MatchesMaterialSearch(const MaterialDefinition& material, std::string_view query) noexcept
    {
        constexpr std::string_view spaces = " \t\r\n";
        while (!query.empty())
        {
            const auto start = query.find_first_not_of(spaces);
            if (start == std::string_view::npos)
            {
                break;
            }
            query.remove_prefix(start);
            const auto end = query.find_first_of(spaces);
            const auto word = end == std::string_view::npos ? query : std::string_view(query.data(), end);
            if (!Spark::Ui::ContainsIgnoreCase(material.name, word) &&
                !Spark::Ui::ContainsIgnoreCase(material.shaderPath, word) &&
                !Spark::Ui::ContainsIgnoreCase(material.filePath, word))
            {
                return false;
            }
            query.remove_prefix(word.size());
        }
        return true;
    }
} // namespace SparkEditor
