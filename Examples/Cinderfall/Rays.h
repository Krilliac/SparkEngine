#pragma once
#include "Fracture.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>

// One instance per in-flight slot. Each slot owns the upload data, scratch
// and acceleration structures until its direct queue fence retires.
class Rays
{
    using Buffer = Microsoft::WRL::ComPtr<ID3D12Resource>;
    Buffer vertices, bottom, top, scratch, instances;
    static void Require(HRESULT hr)
    {
        if (FAILED(hr))
            throw std::runtime_error("DXR allocation or interface failed");
    }
    static Buffer Allocate(ID3D12Device* device, UINT64 bytes, bool upload, bool structure = false)
    {
        if (!bytes)
            throw std::runtime_error("DXR prebuild returned zero bytes");
        D3D12_HEAP_PROPERTIES props{};
        props.Type = upload ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (!upload)
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        Buffer b;
        Require(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &d,
                                                upload      ? D3D12_RESOURCE_STATE_GENERIC_READ
                                                : structure ? D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE
                                                            : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                nullptr, IID_PPV_ARGS(&b)));
        return b;
    }
    static void Submit(ID3D12GraphicsCommandList4* cmd, D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs,
                       const Buffer& result, const Buffer& temp)
    {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
        build.Inputs = inputs;
        build.DestAccelerationStructureData = result->GetGPUVirtualAddress();
        build.ScratchAccelerationStructureData = temp->GetGPUVirtualAddress();
        cmd->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        cmd->ResourceBarrier(1, &barrier);
    }

  public:
    D3D12_GPU_VIRTUAL_ADDRESS Build(ID3D12Device* device, ID3D12GraphicsCommandList* list, const Shard* current,
                                    bool maskRays)
    {
        using namespace DirectX;
        Microsoft::WRL::ComPtr<ID3D12Device5> gpu;
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> cmd;
        Require(device->QueryInterface(IID_PPV_ARGS(&gpu)));
        Require(list->QueryInterface(IID_PPV_ARGS(&cmd)));
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS scene{};
        scene.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        scene.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        scene.NumDescs = Fracture::Count;
        if (!bottom)
        {
            // A single unit cube is shared by all transformed shard proxies.
            constexpr unsigned ids[] = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                                        2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};
            XMFLOAT3 points[36];
            for (unsigned i = 0; i < 36; ++i)
                points[i] = {ids[i] & 1 ? 1.f : -1.f, ids[i] & 2 ? 1.f : -1.f, ids[i] & 4 ? 1.f : -1.f};
            vertices = Allocate(device, sizeof(points), true);
            void* mapped = nullptr;
            D3D12_RANGE empty{};
            Require(vertices->Map(0, &empty, &mapped));
            std::memcpy(mapped, points, sizeof(points));
            vertices->Unmap(0, nullptr);
            D3D12_RAYTRACING_GEOMETRY_DESC geom{};
            geom.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            geom.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
            geom.Triangles.VertexBuffer = {vertices->GetGPUVirtualAddress(), sizeof(XMFLOAT3)};
            geom.Triangles.VertexCount = 36;
            geom.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS mesh{};
            mesh.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            mesh.NumDescs = 1;
            mesh.pGeometryDescs = &geom;
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO a{}, b{};
            gpu->GetRaytracingAccelerationStructurePrebuildInfo(&mesh, &a);
            gpu->GetRaytracingAccelerationStructurePrebuildInfo(&scene, &b);
            bottom = Allocate(device, a.ResultDataMaxSizeInBytes, false, true);
            top = Allocate(device, b.ResultDataMaxSizeInBytes, false, true);
            scratch = Allocate(device, (std::max)(a.ScratchDataSizeInBytes, b.ScratchDataSizeInBytes), false);
            instances = Allocate(device, Fracture::Count * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), true);
            Submit(cmd.Get(), mesh, bottom, scratch);
        }
        void* data = nullptr;
        D3D12_RANGE empty{};
        Require(instances->Map(0, &empty, &data));
        auto* out = static_cast<D3D12_RAYTRACING_INSTANCE_DESC*>(data);
        unsigned count = 0;
        for (unsigned i = 0; i < Fracture::Count; ++i)
        {
            const auto& p = current[i];
            if (p.halfLength <= 0)
                continue;
            auto q = XMVectorSet(p.rotation[0], p.rotation[1], p.rotation[2], p.rotation[3]);
            auto world = XMMatrixScaling(p.halfLength, p.halfWidth, p.halfDepth) * XMMatrixRotationQuaternion(q) *
                         XMMatrixTranslation(p.center[0], p.center[1], p.center[2]);
            XMFLOAT3X4 transform;
            XMStoreFloat3x4(&transform, world);
            D3D12_RAYTRACING_INSTANCE_DESC d{};
            std::memcpy(d.Transform, &transform, sizeof(transform));
            d.InstanceMask = maskRays ? 0 : 255;
            d.InstanceID = i;
            d.AccelerationStructure = bottom->GetGPUVirtualAddress();
            out[count++] = d;
        }
        if (!count)
        {
            D3D12_RAYTRACING_INSTANCE_DESC hidden{};
            hidden.Transform[0][0] = hidden.Transform[1][1] = hidden.Transform[2][2] = 1;
            hidden.AccelerationStructure = bottom->GetGPUVirtualAddress();
            out[count++] = hidden;
        }
        instances->Unmap(0, nullptr);
        scene.InstanceDescs = instances->GetGPUVirtualAddress();
        scene.NumDescs = count;
        Submit(cmd.Get(), scene, top, scratch);
        return top->GetGPUVirtualAddress();
    }
};
