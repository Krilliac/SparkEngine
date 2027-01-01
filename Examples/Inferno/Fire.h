#pragma once

// Included inside namespace Inferno after Compile() and Buffer().
namespace Alpine
{
    namespace FireSim
    {
        constexpr UINT Side = 96, Cells = Side * Side, Hertz = 8, Last = 48 * Hertz;
        constexpr size_t Samples = size_t(Last + 1) * Cells;
        static_assert(2 * Cells == FireField{}.size() && sizeof(XMFLOAT4) == 16);
        inline std::vector<XMFLOAT4> history;

        // Layout matches FireParams in Fire.hlsl.
        struct Parameters
        {
            UINT tick = 0, side = Side, hertz = Hertz;
            int wind = 1;
            float addedMoisture = 0, fuelScale = 1;
            UINT lightning = 1, rain = 1;
        };
        static_assert(sizeof(Parameters) == 8 * sizeof(UINT));

        struct Measurements
        {
            double burned = 0, burnX = 0, smoke = 0, smokeX = 0, lateHeat = 0, lateWet = 0;
        };

        inline Measurements Measure(const XMFLOAT4* data)
        {
            Measurements m;
            for (UINT i = 0; i < Cells; ++i)
            {
                const auto& peak = data[28 * Hertz * Cells + i];
                const auto& rain = data[44 * Hertz * Cells + i];
                const float offset = float(i % Side) + 0.5f - Side / 2 + 10; // metres from the strike
                m.burned += peak.y;
                m.burnX += peak.y * offset;
                m.smoke += peak.z;
                m.smokeX += peak.z * offset;
                m.lateHeat += rain.x;
                m.lateWet += rain.w;
            }
            m.burnX /= std::max(1.0, m.burned);
            m.smokeX /= std::max(1.0, m.smoke);
            return m;
        }

        inline ComPtr<ID3D12RootSignature> Signature(ID3D12Device* device)
        {
            D3D12_ROOT_PARAMETER params[2]{};
            params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            params[0].Constants = {0, 0, sizeof(Parameters) / sizeof(UINT)};
            params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            D3D12_ROOT_SIGNATURE_DESC desc{};
            desc.NumParameters = 2;
            desc.pParameters = params;
            ComPtr<ID3DBlob> blob;
            Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr),
                  "Serialize fire simulation signature");
            ComPtr<ID3D12RootSignature> root;
            Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
                  "Create fire simulation signature");
            return root;
        }

        inline ComPtr<ID3D12Resource> ReadbackBuffer(ID3D12Device* device, D3D12_RESOURCE_DESC desc)
        {
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
            desc.Flags = D3D12_RESOURCE_FLAG_NONE;
            ComPtr<ID3D12Resource> result;
            Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                  nullptr, IID_PPV_ARGS(&result)), "Create fire readback");
            return result;
        }
    } // namespace FireSim

    // Bilinear in world XZ at metre cell centres, then linear between 125 ms
    // states. The lightning impulse is instantaneous, so never anticipate it.
    inline XMFLOAT4 Fire(float x, float z, float t) noexcept
    {
        using namespace FireSim;
        if (history.empty() || !(std::abs(x) <= 48 && std::abs(z) <= 48 && std::isfinite(t)))
            return {};
        const float u = std::clamp(x + 47.5f, 0.f, 95.f);
        const float v = std::clamp(z + 47.5f, 0.f, 95.f);
        const UINT i = std::min(UINT(u), Side - 2), j = std::min(UINT(v), Side - 2);
        const float tick = std::clamp(t * Hertz, 0.f, float(Last));
        const UINT k = std::min(UINT(tick), Last - 1);
        auto sample = [&](UINT frame)
        {
            const auto* p = history.data() + frame * Cells + j * Side + i;
            auto row = [&](UINT offset)
            {
                return XMVectorLerp(XMLoadFloat4(p + offset), XMLoadFloat4(p + offset + 1), u - i);
            };
            return XMVectorLerp(row(0), row(Side), v - j);
        };
        XMFLOAT4 state;
        XMStoreFloat4(&state, XMVectorLerp(sample(k), sample(k + 1), k == 5 * Hertz - 1 ? 0.f : tick - k));
        return state;
    }

    // Interpolate consumption, never the sentinel. Trees at the burn perimeter
    // may receive enough heat for charring without crossing the fall threshold.
    inline float FallTime(float x, float z) noexcept
    {
        constexpr float threshold = 0.70f;
        auto burned = [&](UINT tick) { return Fire(x, z, float(tick) / FireSim::Hertz).y; };
        UINT lo = 0, hi = FireSim::Last;
        if (burned(hi) < threshold)
            return 1000.f;
        while (hi - lo > 1)
        {
            const UINT mid = (hi + lo) / 2;
            if (burned(mid) >= threshold)
                hi = mid;
            else
                lo = mid;
        }
        const float a = burned(lo);
        return (lo + (threshold - a) / (burned(hi) - a)) / FireSim::Hertz;
    }

    inline void InitFire(ID3D12Device* device, ID3D12CommandQueue* queue, bool check)
    {
        using namespace FireSim;
        if (!device || !queue || queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
            throw std::invalid_argument("Inferno needs Spark's direct queue");
        const auto root = Signature(device);
        const auto code = Compile(L"FireCS", L"cs_6_5", L"Fire.hlsl");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.CS = {code.data(), code.size()};
        ComPtr<ID3D12PipelineState> pso;
        Check(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso)), "Create FireCS pipeline");

        constexpr size_t bytes = Samples * sizeof(XMFLOAT4);
        const auto gpu = Buffer(device, bytes, false);
        const auto readback = ReadbackBuffer(device, gpu->GetDesc());
        Commands<1> commands(device, queue);
        history.resize(Samples);
        auto run = [&](Parameters params, bool save = false)
        {
            auto* list = commands.Begin();
            list->SetComputeRootSignature(root.Get());
            list->SetPipelineState(pso.Get());
            list->SetComputeRootUnorderedAccessView(1, gpu->GetGPUVirtualAddress());
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = gpu.Get();
            for (params.tick = 0; params.tick <= Last; ++params.tick)
            {
                if (params.tick)
                    list->ResourceBarrier(1, &barrier);
                list->SetComputeRoot32BitConstants(0, sizeof(params) / sizeof(UINT), &params, 0);
                list->Dispatch((Side + 7) / 8, (Side + 7) / 8, 1);
            }
            commands.timer.Mark(list);
            Transition(list, gpu.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->CopyResource(readback.Get(), gpu.Get());
            Transition(list, gpu.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            commands.Submit();
            commands.Complete();
            Check(device->GetDeviceRemovedReason(), "Execute FireCS");
            const double ms = commands.timer.ReadMilliseconds(1)[0];

            const D3D12_RANGE range{0, bytes}, noWrites{};
            void* mapped = nullptr;
            Check(readback->Map(0, &range, &mapped), "Map fire history");
            const auto* data = static_cast<const XMFLOAT4*>(mapped);
            const auto result = Measure(data);
            if (save)
                std::memcpy(history.data(), data, bytes);
            readback->Unmap(0, &noWrites);
            if (save)
                std::cerr << std::format("Inferno FireCS GPU {}x{} steps={} Hz={} compute_ms={:.3f}\n",
                                         Side, Side, Last, Hertz, ms);
            return result;
        };

        const auto main = run({}, true);
        if (!(main.burned > 100 && main.smoke > 100 && main.lateWet > 0.8 * Cells))
            throw std::runtime_error("Missing fire, smoke or rain in GPU history");
        if (!check)
            return;
        for (size_t i = 0; i < Samples; ++i)
        {
            const auto& s = history[i];
            if (!(s.x >= 0 && s.x <= 1 && s.y >= 0 && s.y <= 1 && s.z >= 0 && s.z <= 1 && s.w >= 0 && s.w <= 1) ||
                (i >= Cells && s.y < history[i - Cells].y))
                throw std::runtime_error("Invalid GPU fire state or reversed consumption");
        }

        // Change one input per dispatch chain. The saved history still belongs
        // to the production run, including when CheckScene builds its meshes.
        const auto reverse = run({.wind = -1});
        const auto moist = run({.addedMoisture = 0.32f});
        const auto sparse = run({.fuelScale = 0.4f});
        const auto quiet = run({.lightning = 0});
        const auto dry = run({.rain = 0});
        const float a = FallTime(-10, 0), b = FallTime(3, 0), c = FallTime(12, 0);
        std::cerr << std::format("Inferno FireCS controls wind_x={:.2f} reverse_x={:.2f} burned={:.2f} moist={:.2f} "
                                 "low_fuel={:.2f} no_lightning={:.2f} rain_heat={:.2f} no_rain_heat={:.2f} "
                                 "smoke_x={:.2f} reverse_smoke_x={:.2f} falls={:.2f},{:.2f},{:.2f}\n",
                                 main.burnX, reverse.burnX, main.burned, moist.burned, sparse.burned, quiet.burned,
                                 main.lateHeat, dry.lateHeat, main.smokeX, reverse.smokeX, a, b, c);
        if (!(main.burnX > 4 && reverse.burnX < -4 && main.smokeX > main.burnX && reverse.smokeX < reverse.burnX &&
              moist.burned > 0 && moist.burned < 0.7 * main.burned &&
              sparse.burned > 0 && sparse.burned < 0.7 * main.burned &&
              quiet.burned == 0 && quiet.smoke == 0 && quiet.lateWet > 0.8 * Cells &&
              dry.lateHeat > 100 && main.lateHeat < 0.05 * dry.lateHeat && dry.lateWet < 0.2 * Cells &&
              Fire(-10, 0, 4.99f).x == 0 && Fire(-10, 0, 5).x > 0.9f &&
              a > 9 && a + 3 < b && b + 2 < c && c < 35 && FallTime(-40, 40) == 1000.f))
            throw std::runtime_error("Inferno GPU fire control failed");
    }
} // namespace Alpine
