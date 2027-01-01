// Two triangle acceleration structures. The immutable shell is built once.
// Moving fabric, door and drawer vertices live in the fenced frame slot.
struct Trace
{
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12Resource> fixedVertices, building, moving, instances, top, scratch, probes;
    D3D12_RAYTRACING_GEOMETRY_DESC geometry[2]{};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs[3]{};
    Mesh animated;
    bool first = true;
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
        Mesh villa;
        BuildVilla(villa);
        BuildMoving(animated, 0, 1, 0, 0);
        Validate(villa);
        Validate(animated);
        if (animated.size() > 131072)
            throw std::runtime_error("Dynamic mesh exceeds upload capacity");
        fixedVertices = Buffer(d, villa.size() * sizeof(Vertex), true);
        Upload(fixedVertices.Get(), villa.data(), villa.size() * sizeof(Vertex));
        std::cout << std::format("DXR 1.1 triangles static={} dynamic={}\n", villa.size() / 3, animated.size() / 3);
        UINT64 bytes = 0;
        for (int i = 0; i < 3; i++)
        {
            auto& in = inputs[i];
            if (i < 2)
            {
                auto& g = geometry[i];
                g.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
                g.Triangles.VertexBuffer = {fixedVertices->GetGPUVirtualAddress(), sizeof(Vertex)};
                g.Triangles.VertexCount = UINT(i ? animated.size() : villa.size());
                g.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
                in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
                in.Flags = i ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD
                             : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
                in.NumDescs = 1;
                in.pGeometryDescs = &g;
            }
            else
            {
                in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
                in.NumDescs = 2;
            }
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
            device->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
            bytes = std::max(bytes, info.ScratchDataSizeInBytes);
            (i == 0 ? building : i == 1 ? moving : top) = Buffer(d, info.ResultDataMaxSizeInBytes, false, true);
        }
        D3D12_RAYTRACING_INSTANCE_DESC desc[2]{};
        for (int i = 0; i < 2; i++)
        {
            auto& a = desc[i];
            a.Transform[0][0] = a.Transform[1][1] = a.Transform[2][2] = 1;
            a.InstanceID = i;
            a.InstanceMask = 255;
            a.AccelerationStructure = (i ? moving : building)->GetGPUVirtualAddress();
        }
        instances = Buffer(d, sizeof(desc), true);
        Upload(instances.Get(), desc, sizeof(desc));
        inputs[2].InstanceDescs = instances->GetGPUVirtualAddress();
        scratch = Buffer(d, bytes, false);
        probes = Buffer(d, 32 * 8 * 40 * 4 * 16, false);
    }
    void Build(ID3D12GraphicsCommandList* cmd, Slot& slot, const Constants& c)
    {
        animated.clear();
        BuildMoving(animated, c.time, c.wind, c.open, c.drawer);
        if (animated.size() != geometry[1].Triangles.VertexCount)
            throw std::runtime_error("Changed topology");
        Upload(slot.vertices.Get(), animated.data(), animated.size() * sizeof(Vertex));
        geometry[1].Triangles.VertexBuffer.StartAddress = slot.vertices->GetGPUVirtualAddress();
        ComPtr<ID3D12GraphicsCommandList4> list;
        Check(cmd->QueryInterface(IID_PPV_ARGS(&list)), "DXR command list");
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        list->ResourceBarrier(1, &barrier);
        for (int i = first ? 0 : 1; i < 3; i++)
        {
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
            build.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
            build.Inputs = inputs[i];
            build.DestAccelerationStructureData = (i == 0 ? building : i == 1 ? moving : top)->GetGPUVirtualAddress();
            list->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
            list->ResourceBarrier(1, &barrier);
        }
        first = false;
    }
};
