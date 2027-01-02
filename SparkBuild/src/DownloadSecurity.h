#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace SparkBuild::DownloadSecurity
{
    // Validate HTTP(S) URL syntax before handing it to platform networking APIs.
    // Async-safe, allocates no resources, and permits explicit ports and queries.
    [[nodiscard]] bool IsValidHttpUrl(std::string_view url);

    // Restrict curl redirects to HTTPS when the original request was HTTPS.
    // HTTP callers may redirect only within the HTTP(S) protocol family.
    [[nodiscard]] std::string RedirectProtocolPolicy(std::string_view sourceUrl);

    // Compute and verify lowercase hexadecimal SHA-256 digests using bounded memory.
    [[nodiscard]] bool ComputeSha256(const std::filesystem::path& path, std::string& digest, std::string& error);
    [[nodiscard]] bool VerifySha256(const std::filesystem::path& path, std::string_view expectedDigest,
                                    std::string& error);
} // namespace SparkBuild::DownloadSecurity
