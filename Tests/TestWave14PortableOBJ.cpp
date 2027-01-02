#include "TestFramework.h"

#include "Core/Platform.h"
#include "Graphics/OBJStaticMeshLoader.h"
#ifndef SPARK_PLATFORM_WINDOWS
#include "Graphics/AssetPipeline.h"
#include "Graphics/Mesh.h"
#include "Graphics/GraphicsEngineRHI.h"
#include "Graphics/RHI/RHIBridge.h"
#include "Utils/ScopeGuard.h"
#include "Graphics/RHI/RHIResources.h"
#endif

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace
{
    struct PortableObjFixture
    {
        std::filesystem::path root;
        std::filesystem::path obj;

        bool Write()
        {
            namespace fs = std::filesystem;
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            const auto directory = fs::temp_directory_path() / ("spark-obj-colors-" + std::to_string(stamp));
            if (!fs::create_directory(directory))
            {
                return false;
            }
            root = directory;
            if (!fs::create_directory(root / "art"))
            {
                return false;
            }
            obj = root / "art" / "badge.OBJ";
            std::ofstream mtl(obj.parent_path() / "paint.mtl");
            mtl << "newmtl Claret\nKd 0.8 0.1 0.2\nnewmtl Jade\nKd 0.1 0.9 0.3\n";
            mtl.close();
            std::ofstream file(obj);
            // The same authored corner occurs in three ranges. The third face
            // also puts a second UV on the original position and normal.
            file << "mtllib paint.mtl\n"
                    "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\nvn 0 0 2\n"
                    "vt 0 0\nvt 1 0\nvt 0 1\nvt 1 1\nvt 0.125 0.25\n"
                    "usemtl Claret\nf 1/1/1 2/2/1 3/3/1\n"
                    "usemtl Jade\nf 2/2/1 4/4/1 3/3/1\n"
                    "usemtl Claret\nf 1/5/1 2/2/1 3/3/1\n";
            file.close();
            return file.good() && mtl.good();
        }

        ~PortableObjFixture()
        {
            if (!root.empty())
            {
                std::error_code ec;
                std::filesystem::remove_all(root, ec);
            }
        }
    };

#ifndef SPARK_PLATFORM_WINDOWS
    class PortableObjBuffer final : public Spark::RHI::IRHIBuffer
    {
      public:
        const std::string& GetDebugName() const override { return m_name; }
        void SetDebugName(const std::string& name) override { m_name = name; }
        bool IsValid() const override { return true; }
        const Spark::RHI::RHIBufferDesc& GetDesc() const override { return m_desc; }
        uint64_t GetSize() const override { return m_desc.size; }
        uint32_t GetStride() const override { return m_desc.stride; }
        void* GetNativeHandle() const override { return nullptr; }

      private:
        Spark::RHI::RHIBufferDesc m_desc{};
        std::string m_name;
    };
#endif
} // namespace

TEST(Wave14PortableOBJ_LocalPaletteAndRepeatedBoundaries)
{
    using namespace Spark::Graphics::Detail;
    PortableObjFixture files;
    ASSERT_TRUE(files.Write());
    OBJStaticMeshData mesh;
    std::string error;
    ASSERT_TRUE(LoadOBJStaticMesh(files.obj, mesh, error));
    ASSERT_EQ(mesh.submeshes.size(), 3u);
    ASSERT_EQ(mesh.vertices.size(), 5u);
    ASSERT_EQ(mesh.indices.size(), 9u);
    EXPECT_EQ(mesh.indices[1], mesh.indices[3]);
    EXPECT_EQ(mesh.indices[1], mesh.indices[7]);
    EXPECT_NE(mesh.indices[0], mesh.indices[6]);
    for (size_t i = 0; i < 3; ++i)
    {
        const auto& range = mesh.submeshes[i];
        EXPECT_EQ(range.indexStart, 3u * i);
        EXPECT_EQ(range.indexCount, 3u);
        EXPECT_NEAR(range.diffuseColor[0], i == 1 ? 0.1f : 0.8f, 0.0001f);
        EXPECT_NEAR(range.diffuseColor[1], i == 1 ? 0.9f : 0.1f, 0.0001f);
    }

    ASSERT_TRUE(LoadOBJStaticMesh(files.obj, mesh, error, true));
    ASSERT_EQ(mesh.indices.size(), 9u);
    ASSERT_EQ(mesh.vertices.size(), 7u);
    EXPECT_NE(mesh.indices[1], mesh.indices[3]);
    EXPECT_EQ(mesh.indices[1], mesh.indices[7]);
    ASSERT_TRUE(mesh.indices[6] < mesh.vertices.size());
    EXPECT_NEAR(mesh.vertices[mesh.indices[6]].texCoord[1], 0.75f, 0.0001f);
}

TEST(Wave14PortableOBJ_UnusableNormalsKeepDistinctFaceNormals)
{
    using namespace Spark::Graphics::Detail;
    PortableObjFixture files;
    ASSERT_TRUE(files.Write());
    {
        std::ofstream file(files.obj);
        file << "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\nvn 0 0 0\n"
                "f 1//1 2//1 3//1\nf 1//1 4//1 2//1\n";
    }
    OBJStaticMeshData mesh;
    std::string error;
    ASSERT_TRUE(LoadOBJStaticMesh(files.obj, mesh, error));
    ASSERT_EQ(mesh.indices.size(), 6u);
    EXPECT_NE(mesh.indices[0], mesh.indices[3]);
    ASSERT_TRUE(mesh.indices[0] < mesh.vertices.size() && mesh.indices[3] < mesh.vertices.size());
    EXPECT_NEAR(mesh.vertices[mesh.indices[0]].normal[2], 1.0f, 0.0001f);
    EXPECT_NEAR(mesh.vertices[mesh.indices[3]].normal[1], 1.0f, 0.0001f);
}

#ifndef SPARK_PLATFORM_WINDOWS

TEST(Wave14PortableOBJ_BasicMeshKeepsColorsAndInvalidatesOldRanges)
{
    PortableObjFixture files;
    ASSERT_TRUE(files.Write());
    Mesh mesh;
    ASSERT_TRUE(mesh.LoadFromFile(files.obj.wstring()));
    ASSERT_EQ(mesh.GetSubmeshes().size(), 3u);
    EXPECT_EQ(mesh.GetVertexCount(), 5u);
    EXPECT_EQ(mesh.GetIndexCount(), 9u);
    EXPECT_EQ(mesh.GetSubmeshes()[2].indexStart, 6u);
    EXPECT_NEAR(mesh.GetSubmeshes()[0].diffuseColor.x, 0.8f, 0.0001f);
    EXPECT_NEAR(mesh.GetSubmeshes()[1].diffuseColor.y, 0.9f, 0.0001f);
    EXPECT_NEAR(mesh.GetSubmeshes()[2].diffuseColor.x, 0.8f, 0.0001f);
    ASSERT_EQ(mesh.CreateTriangle(), S_OK);
    EXPECT_TRUE(mesh.GetSubmeshes().empty());
    EXPECT_EQ(mesh.GetIndexCount(), 3u);

    ASSERT_TRUE(mesh.LoadFromFile(files.obj.wstring()));
    ASSERT_TRUE(std::filesystem::remove(files.obj));
    EXPECT_FALSE(mesh.LoadFromFile(files.obj.wstring()));
    EXPECT_EQ(mesh.GetIndexCount(), 0u);
    EXPECT_EQ(mesh.GetVertexCount(), 0u);
    EXPECT_TRUE(mesh.GetSubmeshes().empty());
}

TEST(Wave14PortableOBJ_MeshAssetKeepsSeamColorsAndDropsStaleUploads)
{
    PortableObjFixture files;
    ASSERT_TRUE(files.Write());
    MeshAsset asset(files.obj.string());
    ASSERT_EQ(asset.Load(nullptr), S_OK);
    ASSERT_TRUE(asset.IsLoaded());
    const auto& data = asset.GetMeshData();
    ASSERT_EQ(data.submeshes.size(), 3u);
    ASSERT_EQ(data.vertices.size(), 7u);
    ASSERT_EQ(data.indices.size(), 9u);
    EXPECT_EQ(data.submeshes[1], 3u);
    EXPECT_EQ(data.submeshes[2], 6u);
    for (size_t i = 0; i < data.indices.size(); ++i)
    {
        const bool jade = i >= 3 && i < 6;
        ASSERT_TRUE(data.indices[i] < data.vertices.size());
        const auto& color = data.vertices[data.indices[i]].color;
        EXPECT_NEAR(color.x, jade ? 0.1f : 0.8f, 0.0001f);
        EXPECT_NEAR(color.y, jade ? 0.9f : 0.1f, 0.0001f);
        EXPECT_NEAR(color.w, 1.0f, 0.0001f);
    }
    EXPECT_GT(data.boundingSphereRadius, 0.0f);
    asset.SetRHIBuffers(std::make_unique<PortableObjBuffer>(), std::make_unique<PortableObjBuffer>());
    ASSERT_TRUE(asset.GetRHIVertexBuffer() && asset.GetRHIIndexBuffer());
    ASSERT_TRUE(std::filesystem::remove(files.obj));
    EXPECT_EQ(asset.Load(nullptr), E_FAIL);
    EXPECT_FALSE(asset.IsLoaded());
    EXPECT_TRUE(asset.GetMetadata().state == StreamingState::Failed);
    EXPECT_EQ(asset.GetMetadata().memorySize, 0u);
    EXPECT_EQ(asset.GetMemoryUsage(), 0u);
    EXPECT_EQ(asset.GetMeshData().boundingSphereRadius, 0.0f);
    EXPECT_TRUE(!asset.GetRHIVertexBuffer() && !asset.GetRHIIndexBuffer());
    AssetPipeline pipeline;
    EXPECT_TRUE(pipeline.LoadMesh(files.obj.string()) == nullptr);
}

TEST(Wave14PortableOBJ_HotReloadKeepsLastDrawableAndRetriesSameTimestamp)
{
    namespace fs = std::filesystem;
    PortableObjFixture files;
    ASSERT_TRUE(files.Write());
    auto& rhi = Spark::Graphics::Detail::GetRHI();
    const bool ownsBridge = !rhi.initialized;
    if (ownsBridge)
    {
        rhi.initialized = rhi.bridge.Initialize(nullptr, 640, 480, Spark::RHI::GraphicsBackend::None, false);
    }
    auto cleanup = Spark::MakeScopeExit(
        [&]()
        {
            if (ownsBridge && rhi.initialized)
            {
                rhi.defaultTexture.reset();
                rhi.bridge.Shutdown();
                rhi.initialized = false;
            }
        });
    ASSERT_TRUE(rhi.initialized);
    AssetPipeline pipeline;
    const auto path = files.obj.string();
    auto mesh = std::static_pointer_cast<MeshAsset>(pipeline.LoadAsset(path));
    ASSERT_TRUE(mesh && mesh->IsLoaded());
    auto* originalVB = mesh->GetRHIVertexBuffer();
    auto* originalIB = mesh->GetRHIIndexBuffer();
    ASSERT_TRUE(originalVB && originalIB);
    ASSERT_EQ(mesh->GetIndexCount(), 9u);

    const auto stamp = fs::last_write_time(files.obj) + std::chrono::seconds(8);
    std::ofstream(files.obj) << "v 0 0 0\n";
    fs::last_write_time(files.obj, stamp);
    pipeline.CheckForChangedAssets();
    EXPECT_TRUE(mesh->IsLoaded());
    EXPECT_EQ(mesh->GetIndexCount(), 9u);
    EXPECT_TRUE(mesh->GetRHIVertexBuffer() == originalVB && mesh->GetRHIIndexBuffer() == originalIB);
    EXPECT_TRUE(pipeline.LoadAsset(path).get() == mesh.get());

    // Simulate a completed save within the same stat(2) timestamp interval.
    std::ofstream(files.obj) << "mtllib paint.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl Jade\nf 1 2 3\n";
    fs::last_write_time(files.obj, stamp);
    pipeline.CheckForChangedAssets();
    ASSERT_TRUE(pipeline.LoadAsset(path).get() == mesh.get());
    ASSERT_EQ(mesh->GetIndexCount(), 3u);
    ASSERT_EQ(mesh->GetVertexCount(), 3u);
    EXPECT_NEAR(mesh->GetMeshData().vertices.front().color.y, 0.9f, 0.0001f);
    auto* refreshedVB = mesh->GetRHIVertexBuffer();
    auto* refreshedIB = mesh->GetRHIIndexBuffer();
    ASSERT_TRUE(refreshedVB && refreshedIB);
    EXPECT_EQ(refreshedVB->GetDesc().size, 3u * sizeof(MeshAssetData::Vertex));
    EXPECT_EQ(refreshedIB->GetDesc().size, 3u * sizeof(uint32_t));
    pipeline.CheckForChangedAssets();
    EXPECT_TRUE(mesh->GetRHIVertexBuffer() == refreshedVB && mesh->GetRHIIndexBuffer() == refreshedIB);
}

TEST(Wave14PortableOBJ_ForeignPaletteLeavesNeutralGeometry)
{
    PortableObjFixture files;
    ASSERT_TRUE(files.Write());
    {
        std::ofstream outside(files.root / "palette.mtl");
        outside << "newmtl Other\nKd 0.2 0.3 0.4\n";
        std::ofstream file(files.obj);
        file << "mtllib ../palette.mtl\nusemtl Other\n"
                "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    }
    Mesh mesh;
    ASSERT_TRUE(mesh.LoadFromFile(files.obj.wstring()));
    ASSERT_EQ(mesh.GetSubmeshes().size(), 1u);
    EXPECT_EQ(mesh.GetSubmeshes()[0].diffuseColor.x, 1.0f);
    EXPECT_TRUE(mesh.GetSubmeshes()[0].diffuseTexture.empty());
    MeshAsset asset(files.obj.string());
    ASSERT_EQ(asset.Load(nullptr), S_OK);
    ASSERT_EQ(asset.GetVertexCount(), 3u);
    EXPECT_EQ(asset.GetMeshData().vertices[0].color.x, 1.0f);
}

#endif
