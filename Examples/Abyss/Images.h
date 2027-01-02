// Persistent descriptors. The single graphics queue orders write and read transitions.
struct Images
{
    ComPtr<ID3D12Resource> caustics, radiance;
    ComPtr<ID3D12DescriptorHeap> heap, rtv;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu[3]{};
    void Init(ID3D12Device* device, UINT width, UINT height)
    {
        D3D12_DESCRIPTOR_HEAP_DESC h{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3,
                                     D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
        Check(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap)), "Field descriptors");
        const auto stride = device->GetDescriptorHandleIncrementSize(h.Type);
        auto handle = heap->GetCPUDescriptorHandleForHeapStart();
        auto base = heap->GetGPUDescriptorHandleForHeapStart();
        for (UINT i = 0; i < 3; i++)
            gpu[i].ptr = base.ptr + i * stride;
        h = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
        Check(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&rtv)), "Radiance RTV");
        D3D12_HEAP_PROPERTIES props{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = 512;
        d.Height = 1024;
        d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        Check(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                              nullptr, IID_PPV_ARGS(&caustics)),
              "Caustics texture");
        d.Width = width;
        d.Height = height;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        Check(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                              nullptr, IID_PPV_ARGS(&radiance)),
              "HDR radiance buffer");
        device->CreateRenderTargetView(radiance.Get(), nullptr, rtv->GetCPUDescriptorHandleForHeapStart());
        device->CreateShaderResourceView(caustics.Get(), nullptr, handle);
        handle.ptr += stride;
        device->CreateShaderResourceView(radiance.Get(), nullptr, handle);
        handle.ptr += stride;
        device->CreateUnorderedAccessView(caustics.Get(), nullptr, nullptr, handle);
    }
};
