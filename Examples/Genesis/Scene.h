struct Trace
{
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12Resource> moving, instances, top, scratch;
    D3D12_RAYTRACING_GEOMETRY_DESC geometry[1]{};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs[2]{};
    Mesh animated;
    World world;
    static void Upload(ID3D12Resource* dest, const void* src, size_t n)
    {
        void* ptr = nullptr;
        D3D12_RANGE none{};
        Check(dest->Map(0, &none, &ptr), "Map scene inputs");
        std::memcpy(ptr, src, n);
        dest->Unmap(0, nullptr);
    }
    void Init(ID3D12Device* d)
    {
        Check(d->QueryInterface(IID_PPV_ARGS(&device)), "DXR device");
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 opt{};
        Check(d->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opt, sizeof(opt)), "DXR capability");
        if (opt.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
            throw std::runtime_error("DXR 1.1 required");
        animated.reserve(MaxVertices);
        UINT64 bytes = 0;
        for (int i = 0; i < 2; i++)
        {
            auto& in = inputs[i];
            if (i == 0)
            {
                auto& g = geometry[i];
                g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                g.Triangles.VertexBuffer = {0, sizeof(Vertex)};
                g.Triangles.VertexCount = UINT(MaxVertices);
                g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
                in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
                in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
                g.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
                in.NumDescs = 1;
                in.pGeometryDescs = &g;
            }
            else
            {
                in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
                in.NumDescs = 1;
            }
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
            device->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
            bytes = std::max(bytes, info.ScratchDataSizeInBytes);
            (i == 0 ? moving : top) = Buffer(d, info.ResultDataMaxSizeInBytes, false, true);
        }
        D3D12_RAYTRACING_INSTANCE_DESC desc[1]{};
        for (int i = 0; i < 1; i++)
        {
            auto& a = desc[i];
            a.Transform[0][0] = a.Transform[1][1] = a.Transform[2][2] = 1;
            a.InstanceID = i;
            a.InstanceMask = 255;
            a.AccelerationStructure = (moving)->GetGPUVirtualAddress();
        }
        instances = Buffer(d, sizeof(desc), true);
        Upload(instances.Get(), desc, sizeof(desc));
        inputs[1].InstanceDescs = instances->GetGPUVirtualAddress();
        scratch = Buffer(d, bytes, false);
    }
    void Build(ID3D12GraphicsCommandList* cmd, Slot& slot, const Constants& c, bool wait)
    {
        animated.clear();
        world.Build(animated, c.x, c.y, c.z, c.time, c.flags, wait);
        if (animated.empty() || animated.size() % 3 || animated.size() > MaxVertices)
            throw std::runtime_error("Bad streamed geometry size");
        // Use world-space phase so the breeze travels through the grove without
        // restarting at page boundaries. A cutout and its shadow share one BLAS.
        if (c.y < 180 && c.turbulence > 0)
        {
            for (auto& vertex : animated)
            {
                if (vertex.material < 3 || vertex.material > 5)
                    continue;
                auto& p = vertex.p;
                const float distance2 = p.x * p.x + p.z * p.z;
                if (distance2 >= 14400)
                    continue;
                float phase = .39f * (p.x + c.eye.x) + .62f * (p.z + c.eye.z) + .32f * (p.y + c.eye.y);
                float gust = std::sin(phase + 2.4f * c.time) + .26f * std::sin(3.7f * phase + 4.4f * c.time);
                float strength = vertex.material == 3 ? .039f : .011f;
                p.x += gust * strength * c.turbulence * Alpine::Ease(1 - distance2 / 14400) *
                       Alpine::Ease((180 - c.eye.y) / 85);
            }
        }
        geometry[0].Triangles.VertexCount = UINT(animated.size());
        Upload(slot.vertices.Get(), animated.data(), animated.size() * sizeof(Vertex));
        geometry[0].Triangles.VertexBuffer.StartAddress = slot.vertices->GetGPUVirtualAddress();
        ComPtr<ID3D12GraphicsCommandList4> list;
        Check(cmd->QueryInterface(IID_PPV_ARGS(&list)), "DXR command list");
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        list->ResourceBarrier(1, &barrier);
        for (int i = 0; i < 2; i++)
        {
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
            build.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
            build.Inputs = inputs[i];
            build.DestAccelerationStructureData = (i == 0 ? moving : top)->GetGPUVirtualAddress();
            list->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
            list->ResourceBarrier(1, &barrier);
        }
    }
};
