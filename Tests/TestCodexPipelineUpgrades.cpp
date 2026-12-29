// Register alongside TestSparkBuildConfig.cpp when SparkBuildCore is enabled.
#include "TestFramework.h"

#include "../SparkBuild/src/ArchiveExtraction.h"
#include "../SparkBuild/src/Config.h"
#include "../SparkBuild/src/DownloadSecurity.h"
#include "../SparkBuild/src/PathSecurity.h"
#include "../SparkShaderCompiler/src/BatchOutputPath.h"

#include <filesystem>
#include <sstream>
#include <string>

TEST(CodexPipeline_BatchPathsPreserveNestedLayout)
{
    using SparkShaderCompiler::SafeBatchRelativePath;
    const auto nested = SafeBatchRelativePath(R"(shaders\water/deep\SurfacePS.hlsl)", "shaders/");
    EXPECT_TRUE(nested.has_value());
    if (nested)
        EXPECT_EQ(nested->generic_string(), std::string("water/deep/SurfacePS.hlsl"));
    EXPECT_TRUE(SafeBatchRelativePath("../src/BasicVS.hlsl", "../src").has_value());
    EXPECT_TRUE(SafeBatchRelativePath("src/a/../BasicVS.hlsl", "src/a/..").has_value());
    EXPECT_TRUE(SafeBatchRelativePath("./BasicVS.hlsl", ".").has_value());
}

TEST(CodexPipeline_BatchPathsRejectAmbiguousSuffixes)
{
    using SparkShaderCompiler::SafeBatchRelativePath;
    EXPECT_FALSE(SafeBatchRelativePath("x.hlsl", "").has_value());
    EXPECT_FALSE(SafeBatchRelativePath("src/folder/", "src").has_value());
    EXPECT_FALSE(SafeBatchRelativePath(R"(src\..\outside.hlsl)", "src").has_value());
    EXPECT_FALSE(SafeBatchRelativePath("src/link/../x.hlsl", "src").has_value());
    EXPECT_FALSE(SafeBatchRelativePath("src/C:escape.hlsl", "src").has_value());
    EXPECT_FALSE(SafeBatchRelativePath("src/dir./x.hlsl", "src").has_value());
    EXPECT_FALSE(SafeBatchRelativePath("src/Com1.hlsl", "src").has_value());
    EXPECT_FALSE(SafeBatchRelativePath(std::string("src/x\0.hlsl", 11), "src").has_value());
}

TEST(CodexPipeline_ArtifactKeysDetectMixedExtensionCollisions)
{
    using SparkShaderCompiler::BatchOutputKey;
    const auto key = [](std::filesystem::path source) { return BatchOutputKey(source.replace_extension(".cso")); };
    EXPECT_TRUE(key("a/BasicVS.hlsl") == key(R"(A\basicvs.vs)"));
    EXPECT_TRUE(key("a/BasicVS.hlsl") != key("b/BasicVS.vs"));
}

TEST(CodexPipeline_ZipNamesRejectWin32Aliases)
{
    using namespace SparkBuild::ArchiveExtraction;
    for (const char* name : {"dir/NuL.txt", "aux /shader", "lib/LPT9.log", "dir./file", "folder /file", "C:relative",
                             "//server/share", R"(a\..\b)", "name:stream", "dir/.. /file"})
        EXPECT_FALSE(IsSafeMemberName(name, MemberSyntax::Zip));
    EXPECT_TRUE(IsSafeMemberName("lib/com10.dll", MemberSyntax::Zip));
    EXPECT_TRUE(IsSafeMemberName("share/auxiliary/", MemberSyntax::Zip));
    EXPECT_TRUE(IsSafeMemberName("./bin/tool", MemberSyntax::Tar));
}

TEST(CodexPipeline_ProgramNamesRejectEmbeddedTerminators)
{
    using SparkBuild::PathSecurity::IsBareProgramName;
    EXPECT_TRUE(IsBareProgramName("cmake"));
    EXPECT_FALSE(IsBareProgramName(std::string("git\0.exe", 8)));
    EXPECT_FALSE(IsBareProgramName("../bin/cmake"));
}

TEST(CodexPipeline_DownloadAuthorityAndRedirects)
{
    using namespace SparkBuild::DownloadSecurity;
    EXPECT_TRUE(IsValidHttpUrl("Https://example.org:8443/files/a%20b.zip?part=1&x=2"));
    EXPECT_TRUE(IsValidHttpUrl("https://[::1]:443/file"));
    EXPECT_EQ(RedirectProtocolPolicy("hTtPs://example.org"), std::string("=https"));
    EXPECT_EQ(RedirectProtocolPolicy("http://example.org"), std::string("=http,https"));
    for (const char* url : {"https:///file", "https://example.org:65536/", "https://example.org:/", "file:///a",
                            "https://user@example.org/", "https://example.org/%", "https://example.org/\r\n"})
        EXPECT_FALSE(IsValidHttpUrl(url));
}

TEST(CodexPipeline_ConfigRejectsPartialReadsTransactionally)
{
    SparkBuild::ConfigManager manager;
    manager.config.buildPath = "original";
    std::istringstream broken("[Paths]\nBuildPath=new\n");
    broken.setstate(std::ios::badbit);
    EXPECT_FALSE(manager.LoadFromStream(broken));
    std::istringstream invalid("[Paths]\nBuildPath=new\n[Build]\nParallelJobs=2workers\n");
    EXPECT_FALSE(manager.LoadFromStream(invalid));
    EXPECT_EQ(manager.config.buildPath, std::string("original"));
}

TEST(CodexPipeline_ConfigPreservesEqualsAndSpaces)
{
    SparkBuild::ConfigManager manager;
    std::istringstream input("[Paths]\r\nBuildPath = out = release\r\n[Build]\r\nParallelJobs=0\r\n");
    EXPECT_TRUE(manager.LoadFromStream(input));
    EXPECT_EQ(manager.config.buildPath, std::string("out = release"));
    EXPECT_NE(manager.BuildCMakeBuildCommand().find("\"out = release\""), std::string::npos);
}
