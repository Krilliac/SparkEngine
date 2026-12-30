/**
 * @file MaterialEditorFiles.cpp
 * @brief Read and write the material editor's .spkmat assets.
 */
#include "MaterialEditorPanel.h"
#include "MaterialEditorMaterialParser.h"
#include "Utils/FileUtils.h"
#include "Utils/LogMacros.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>

namespace SparkEditor
{
    void MaterialEditorPanel::OpenMaterial(const std::string& materialPath)
    {
        for (int index = 0; index < static_cast<int>(m_materials.size()); ++index)
        {
            if (m_materials[index].filePath == materialPath)
            {
                m_selectedMaterialIndex = index;
                SetVisible(true);
                return;
            }
        }
        const auto path = Spark::FileUtils::PathFromUtf8(materialPath);
        std::error_code error;
        constexpr uintmax_t maximumBytes = kMaxMaterialTextBytes;
        const auto size = std::filesystem::file_size(path, error);
        if (error || size > maximumBytes)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: cannot read material '%s'",
                            materialPath.c_str());
            return;
        }
        std::ifstream file(path, std::ios::binary);
        std::string contents(static_cast<size_t>(size), '\0');
        if (!file.is_open() || !file.read(contents.data(), static_cast<std::streamsize>(contents.size())) ||
            file.peek() != std::char_traits<char>::eof() || contents.find('\0') != std::string::npos)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: cannot read material '%s'",
                            materialPath.c_str());
            return;
        }
        MaterialDefinition material;
        material.filePath = materialPath;
        if (!ParseMaterialText(contents, material))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: invalid material '%s'", materialPath.c_str());
            return;
        }
        m_materials.push_back(std::move(material));
        m_selectedMaterialIndex = static_cast<int>(m_materials.size()) - 1;
        SetVisible(true);
        NotifyStateChange();
    }

    void MaterialEditorPanel::CreateMaterial(const std::string& name, const std::string& shaderPath)
    {
        MaterialDefinition material;
        material.name = name;
        material.shaderPath = shaderPath;
        material.filePath = "Assets/Materials/" + name + ".spkmat";
        material.isModified = true;
        material.isBuiltIn = false;

        PopulateDefaultPBRParameters(material);

        m_materials.push_back(std::move(material));
        m_selectedMaterialIndex = static_cast<int>(m_materials.size()) - 1;
        SetModified(true);

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Material Editor: created material '%s' (shader='%s')", name.c_str(),
                       shaderPath.c_str());
    }

    bool MaterialEditorPanel::SaveMaterial()
    {
        MaterialDefinition* selected = GetSelectedMaterial();
        if (selected == nullptr)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor, "Material Editor: no material selected to save");
            return false;
        }

        if (selected->isBuiltIn)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor, "Material Editor: cannot save built-in material '%s'",
                           selected->name.c_str());
            return false;
        }

        std::string serialized;
        if (!SerializeMaterialText(*selected, serialized))
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: material cannot round-trip safely");
            return false;
        }

        const auto materialPath = Spark::FileUtils::PathFromUtf8(selected->filePath);
        if (materialPath.empty())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: cannot save to an empty file path");
            return false;
        }
        std::error_code directoryError;
        if (!materialPath.parent_path().empty())
        {
            std::filesystem::create_directories(materialPath.parent_path(), directoryError);
        }
        if (directoryError)
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: cannot create parent directory for '%s': %s",
                            selected->filePath.c_str(), directoryError.message().c_str());
            return false;
        }

        // Serialize the existing .spkmat format through its native path on Windows.
        std::ofstream file(materialPath, std::ios::binary);
        if (!file.is_open())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: failed to open file '%s' for writing",
                            selected->filePath.c_str());
            return false;
        }

        file.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));

        file.flush();
        if (!file.good())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: failed to write material '%s'",
                            selected->filePath.c_str());
            return false;
        }
        file.close();
        if (file.fail())
        {
            SPARK_LOG_ERROR(Spark::LogCategory::Editor, "Material Editor: failed to close material '%s'",
                            selected->filePath.c_str());
            return false;
        }

        selected->isModified = false;
        SetModified(false);
        NotifyStateChange();

        std::cout << "Material Editor: saved material '" << selected->name << "' to '" << selected->filePath << "'\n";
        return true;
    }

} // namespace SparkEditor
