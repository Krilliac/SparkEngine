// Included in NeonDivide after Buffer and Slot. One queue owns both acceleration structures.
struct Trace
{
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12Resource> cube, blas, tlas, scratch, lights, args;
    ComPtr<ID3D12CommandSignature> draw;
    D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bottom{}, top{};
    int built = INT_MAX;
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
        std::cout << std::format("DXR 1.1, {} tower instances, {} lamp records per frame\n", District::Count * 8,
                                 District::Count * 16);
        const int ix[] = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 2, 6, 0, 6, 4,
                          1, 5, 7, 1, 7, 3, 0, 4, 5, 0, 5, 1, 2, 3, 7, 2, 7, 6};
        XMFLOAT3 points[36];
        for (int i = 0; i < 36; i++)
            points[i] = {float(ix[i] & 1), float((ix[i] >> 1) & 1), float(ix[i] >> 2)};
        cube = Buffer(d, sizeof(points), true);
        Upload(cube.Get(), points, sizeof(points));
        geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geometry.Triangles.VertexBuffer = {cube->GetGPUVirtualAddress(), 12};
        geometry.Triangles.VertexCount = 36;
        geometry.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        bottom.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        bottom.NumDescs = 1;
        bottom.pGeometryDescs = &geometry;
        top.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        top.NumDescs = District::Count * 8;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO b{}, t{};
        device->GetRaytracingAccelerationStructurePrebuildInfo(&bottom, &b);
        device->GetRaytracingAccelerationStructurePrebuildInfo(&top, &t);
        blas = Buffer(d, b.ResultDataMaxSizeInBytes, false, true);
        tlas = Buffer(d, t.ResultDataMaxSizeInBytes, false, true);
        scratch = Buffer(d, std::max(b.ScratchDataSizeInBytes, t.ScratchDataSizeInBytes), false);
        lights = Buffer(d, District::Count * 16 * 32, false);
        args = Buffer(d, (4 + 4 * 128) * 16, false);
        D3D12_INDIRECT_ARGUMENT_DESC a{};
        a.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
        D3D12_COMMAND_SIGNATURE_DESC sig{sizeof(D3D12_DRAW_ARGUMENTS), 1, &a};
        Check(d->CreateCommandSignature(&sig, nullptr, IID_PPV_ARGS(&draw)), "GPU traffic signature");
    }
    void Build(ID3D12GraphicsCommandList* cmd, Slot& slot, const District& city)
    {
        Upload(slot.lots.Get(), city.lots.data(), sizeof(city.lots));
        if (built == city.center)
            return;
        ComPtr<ID3D12GraphicsCommandList4> list;
        Check(cmd->QueryInterface(IID_PPV_ARGS(&list)), "DXR command list");
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
        build.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
        if (built == INT_MAX)
        {
            build.Inputs = bottom;
            build.DestAccelerationStructureData = blas->GetGPUVirtualAddress();
            list->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
        }
        list->ResourceBarrier(1, &barrier);
        std::vector<D3D12_RAYTRACING_INSTANCE_DESC> instances(top.NumDescs);
        for (UINT i = 0; i < District::Count; i++)
        {
            const auto& lot = city.lots[i];
            auto r = lot.rect;
            auto box = [&](UINT part, float x, float y, float z, float w, float h, float d)
            {
                auto& a = instances[i * 8 + part];
                a.Transform[0][0] = w;
                a.Transform[1][1] = h;
                a.Transform[2][2] = d;
                a.Transform[0][3] = x;
                a.Transform[1][3] = y;
                a.Transform[2][3] = z;
                a.InstanceID = i * 8 + part;
                a.InstanceMask = 255;
                a.AccelerationStructure = blas->GetGPUVirtualAddress();
            };
            float w = r.z - r.x, d = r.w - r.y, h = lot.height;
            float f = lot.seed * .001f;
            float crown = 1.5f + f * f * 19;
            float cx = r.x + w * (.28f + .41f * f), cz = r.y + d * .51f;
            float side = r.x > 0 ? 1.f : -1.f;
            float edge = side > 0 ? r.x : r.z;
            box(0, r.x, 0, r.y, w, h, d);
            box(1, cx - w * .27f, h - .06f, cz - d * .3f, w * .54f, crown, d * .6f);
            box(2, cx - 1.3f, h + crown - .12f, cz - 1.5f, 2.6f, crown * .4f + 1, 3);
            box(3, cx - .13f, h + crown, cz - .13f, .26f, 3 + 18 * f, .26f);
            box(4, cx - .22f, h + crown + 3 + 18 * f, cz - .22f, .44f, .55f, .44f);
            // Cantilevered shop canopy, curb light standard and luminous head.
            box(5, edge - (side > 0 ? 3.2f : 0.f), 4.8f, r.y, 3.2f, .27f, d);
            float lamp = edge - 3.23f * side;
            box(6, lamp - .075f, 0, cz - .075f, .15f, 6.26f, .15f);
            box(7, lamp - (side > 0 ? 1.95f : .1f), 6.12f, cz - .15f, 2.05f, .18f, .3f);
        }
        Upload(slot.instances.Get(), instances.data(), instances.size() * sizeof(instances.front()));
        build.Inputs = top;
        build.Inputs.InstanceDescs = slot.instances->GetGPUVirtualAddress();
        build.DestAccelerationStructureData = tlas->GetGPUVirtualAddress();
        list->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
        list->ResourceBarrier(1, &barrier);
        built = city.center;
    }
};
