/**
 * @file GraphicsPresetProfile.h
 * @brief Per-user settings persistence for the editor. UI thread only.
 */
#pragma once

#include "Core/EngineSettings.h"
#include "Core/RuntimePackage.h"

#include <exception>
#include <filesystem>
#include <optional>
#include <string>

namespace SparkEditor
{
    /// @brief Read the runtime's defaults without letting Save modify a packaged settings.ini.
    class GraphicsPresetProfile
    {
      public:
        /// @brief Load existing settings transactionally. Never invoke Load on a missing file,
        ///        since it creates defaults and changes what subsequent game launches read.
        bool Load(EngineSettings& settings)
        {
            m_ready = false;
            m_error.clear();
            try
            {
                const auto directory = Spark::UserPaths::NarrowSafeDirectory(Spark::UserPaths::GetUserConfigDir());
                if (!directory.is_absolute())
                {
                    return Fail("The per-user configuration folder is unavailable.");
                }

                m_target = directory / "settings.ini";
                m_stamp = LastWrite();
                auto source = m_target;
                if (!m_stamp)
                {
                    // Match EngineSettings::FindSettingsPath without its write probes or seed copies.
#ifdef SPARK_PLATFORM_WINDOWS
                    const auto root = Spark::RuntimePackage::GetExecutableDirectory();
#else
                    const auto root = std::filesystem::current_path();
#endif
                    if (!root.empty())
                    {
                        for (const auto& base : {root, root.parent_path()})
                        {
                            const auto candidate = base / "Resources" / "Config" / "settings.ini";
                            if (std::filesystem::exists(candidate))
                            {
                                source = candidate;
                                break;
                            }
                        }
                    }
                }

                // EngineSettings folds local values into the main file on Save. Refuse
                // to copy private overrides into the user profile or expose their values.
                if (HasOverrides(m_target) || HasOverrides(source))
                {
                    return Fail("A settings.local.ini override is present. Edit the INI files directly to keep "
                                "private overrides separate.");
                }

                if (std::filesystem::exists(source))
                {
                    if (!std::filesystem::is_regular_file(source) || !settings.Load(source.string()))
                    {
                        return Fail("Cannot read or parse " + source.string() + ". Repair it, then reload.");
                    }
                }
                else
                {
                    settings.ResetToDefaults();
                }

                m_ready = true;
                return true;
            }
            catch (const std::exception& e)
            {
                return Fail(e.what());
            }
        }

        /// @brief Keep dirty edits if another process changed the file or the atomic save failed.
        bool Save(EngineSettings& settings)
        {
            if (!m_ready)
            {
                return false;
            }
            try
            {
                if (LastWrite() != m_stamp || HasOverrides(m_target))
                {
                    return Fail("Settings changed on disk. Reload before saving.");
                }

                std::filesystem::create_directories(m_target.parent_path());
                const std::string path = m_target.string();
                if (settings.GetFilePath() == path)
                {
                    if (!settings.Save())
                    {
                        return Fail("Cannot save " + path);
                    }
                }
                else
                {
                    if (!settings.SaveAs(path))
                    {
                        return Fail("Cannot create " + path);
                    }
                    // SaveAs deliberately retains the source path. Bind subsequent saves
                    // to the new user file and check that the runtime can open it.
                    if (!settings.Load(path))
                    {
                        return Fail("Saved the user file but could not reload it. Check " + path);
                    }
                }
                m_stamp = LastWrite();
                if (!m_stamp)
                {
                    return Fail("The saved settings file could not be found. Reload before saving.");
                }
                m_error.clear();
                return true;
            }
            catch (const std::exception& e)
            {
                return Fail(e.what());
            }
        }

        [[nodiscard]] bool Ready() const { return m_ready; }
        [[nodiscard]] const std::string& Error() const { return m_error; }
        [[nodiscard]] const std::filesystem::path& Target() const { return m_target; }

      private:
        static bool HasOverrides(const std::filesystem::path& file)
        {
            return std::filesystem::exists(file.parent_path() / "settings.local.ini");
        }

        [[nodiscard]] std::optional<std::filesystem::file_time_type> LastWrite() const
        {
            if (!std::filesystem::exists(m_target))
            {
                return std::nullopt;
            }
            return std::filesystem::last_write_time(m_target);
        }

        bool Fail(const std::string& error)
        {
            m_error = error;
            return false;
        }

        std::filesystem::path m_target;
        std::optional<std::filesystem::file_time_type> m_stamp;
        std::string m_error;
        bool m_ready = false;
    };
} // namespace SparkEditor
