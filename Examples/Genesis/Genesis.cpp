#include <io.h>
#include <fcntl.h>
#include "../Cinderfall/CinderFrames.h"
#include <chrono>
#include <fstream>
#include <cmath>
#include <format>
#include <mmsystem.h>
#include <DirectXMath.h>
#include "Kit.h"
#include "World.h"
#include <cstring>
#include "../../SparkEngine/Source/Engine/Cinematic/EnvironmentPreset.h"
#include <dxgi1_4.h>
namespace Genesis
{
    using namespace CinderDX12;
    using Clock = std::chrono::steady_clock;
    // Camera keys use authored seconds. Simulation, input deltas and sound use wall time.
    constexpr float TravelRate = .8f;
    constexpr UINT FlightSeconds = 60;
    static_assert(FlightSeconds * TravelRate == 48.f);
    constexpr std::array ProofSeconds{1u, 6u, 11u, 16u, 21u, 26u, 31u, 34u, 40u, 44u, 51u, 56u, 59u};
    struct Settings : Options
    {
        bool proof = false, checkScene = false, native = false;
        UINT flags = 0, profileCount = 0;
        fs::path profile;
        float turbulence = 1, exposure = 1, weather = .35f;
        bool pipe = false, streamBenchmark = false, baseline = false;
        bool uncapped = false, legacyPacing = false;
        bool referenceSpeed = false;
        UINT Duration() const { return referenceSpeed ? 48u : FlightSeconds; }
        bool Profiling() const { return !profile.empty(); }
        UINT Frame(UINT i) const { return proof ? ProofSeconds.at(i) * fps : start + i; }
    };
    Settings Parse(int argc, wchar_t** argv)
    {
        Settings o;
        o.fps = 60;
        std::vector<std::wstring_view> args;
        int first = 1;
        if (argc > 1 && std::wstring_view(argv[1]) == L"--preset")
        {
            Spark::Cinematic::EnvironmentPreset preset;
            if (argc < 3 || !preset.Load(fs::path(argv[2])))
                throw std::invalid_argument("Cannot read .sparkenv preset");
            o.turbulence = preset.wind;
            if (preset.weather >= 0)
                o.weather = preset.weather;
            o.exposure = preset.intensity;
            first = 3;
        }
        for (int i = first; i < argc; i++)
        {
            std::wstring_view arg = argv[i];
            if (arg == L"--check-scene" && argc == 2)
                o.checkScene = true;
            else if (arg == L"--native")
                o.native = true;
            else if (arg == L"--uncapped")
                o.uncapped = true;
            else if (arg == L"--reference-speed")
                o.referenceSpeed = true;
            else if (arg == L"--legacy-pacing")
                o.legacyPacing = true;
            else if (arg == L"--no-city")
                o.flags |= 1;
            else if (arg == L"--no-forest")
                o.flags |= 2;
            else if (arg == L"--no-flora")
                o.flags |= 4;
            else if (arg == L"--no-clouds")
                o.flags |= 8;
            else if (arg == L"--no-atmosphere")
                o.flags |= 16;
            else if (arg == L"--no-ocean")
                o.flags |= 32;
            else if (arg == L"--no-shadows")
                o.flags |= 64;
            else if (arg == L"--no-bloom")
                o.flags |= 128;
            else if (arg == L"--hdr10")
                o.hdr = 1;
            else if (arg == L"--scrgb")
                o.hdr = 2;
            else
                args.push_back(arg);
        }
        if (o.referenceSpeed && (args.empty() || args[0] != L"--stream-benchmark"))
            throw std::invalid_argument("--reference-speed requires --stream-benchmark");
        if (o.legacyPacing && (o.uncapped || args.empty() || args[0] != L"--live-profile"))
            throw std::invalid_argument("--legacy-pacing requires --live-profile without --uncapped");
        if (args.empty())
        {
            o.native = true;
            return o;
        }
        const auto mode = args[0];
        auto read = [&](size_t i, UINT low, UINT high)
        {
            const auto s = args.at(i);
            if (s.empty() || s.size() > 9 || s.find_first_not_of(L"0123456789") != s.npos)
                throw std::invalid_argument("Expected an unsigned integer");
            const auto n = std::stoul(std::wstring(s));
            if (n < low || n > high)
                throw std::invalid_argument("Argument out of range");
            return static_cast<UINT>(n);
        };
        if (mode == L"--live-profile" && (args.size() == 2 || args.size() == 3))
        {
            o.profile = args[1];
            if (o.profile.empty() || fs::exists(o.profile))
                throw std::invalid_argument("Use a new live profile CSV path");
            // With no frame budget, profile one real-time flight on any refresh rate.
            if (args.size() == 3)
                o.profileCount = read(2, 60, 6000);
            o.native = true;
            o.width = 1280;
            o.height = 720;
            return o;
        }
        if (o.uncapped)
            throw std::invalid_argument("--uncapped requires a live display");
        if (o.hdr)
            throw std::invalid_argument("HDR requires a live display");
        o.pipe = mode == L"--pipe";
        o.baseline = mode == L"--stream-baseline";
        o.streamBenchmark = o.baseline || mode == L"--stream-benchmark";
        o.benchmark = mode == L"--benchmark" || o.streamBenchmark;
        if (o.streamBenchmark)
            o.native = true;
        const size_t offset = (o.pipe || o.benchmark) ? 1 : 2;
        if (mode == L"--proof" && (args.size() == 2 || args.size() == 3))
        {
            o.proof = true;
            o.width = 960;
            o.height = 540;
            o.count = static_cast<UINT>(ProofSeconds.size());
            if (args.size() == 3)
                o.quality = read(2, 1, 1);
        }
        else if ((mode == L"--capture" || o.benchmark || o.pipe) &&
                 (args.size() == offset + 5 || args.size() == offset + 6))
        {
            o.fps = read(offset + 2, 1, 240);
            o.start = read(offset, 0, o.Duration() * o.fps - 1);
            o.count = read(offset + 1, 1, o.Duration() * o.fps - o.start);
            o.width = read(offset + 3, 1, 8192);
            o.height = read(offset + 4, 1, 8192);
            if (args.size() == offset + 6)
                o.quality = read(offset + 5, 1, 1);
        }
        else
            throw std::invalid_argument(
                "Genesis [--live-profile CSV [COUNT] [--uncapped | --legacy-pacing] | --proof DIR | "
                "(--capture DIR | --benchmark | --stream-benchmark | --stream-baseline) "
                "START COUNT FPS WIDTH HEIGHT [1]]");
        if (!o.benchmark && !o.pipe)
        {
            o.directory = args[1];
            if (!fs::is_directory(o.directory))
                throw std::invalid_argument("Capture directory must exist");
        }
        return o;
    }

    using namespace DirectX;
    struct Constants
    {
        XMFLOAT3 eye;
        float time;
        XMFLOAT3 forward;
        float aspect;
        XMFLOAT3 right;
        float tanHalf;
        XMFLOAT3 up;
        float padding;
        float width, height;
        UINT flags, samples;
        float turbulence, exposure, hdr, roll;
        XMFLOAT3 sun;
        float weather;
        // CPU only. The GPU works in eye-relative metres.
        double x, y, z;
        void Move(double px, double py, double pz)
        {
            x = px;
            y = py;
            z = pz;
            eye = {float(x), float(y), float(z)};
        }
    };
    static_assert(offsetof(Constants, x) == 112 && sizeof(Vertex) == 32);
    Constants Camera(float t, float width, float height, const Settings& settings)
    {
        Constants c{};
        c.time = t;
        if (!settings.referenceSpeed)
            t *= TravelRate;
        c.width = width;
        c.height = height;
        c.aspect = width / height;
        c.flags = settings.flags;
        c.samples = (!settings.native && width <= 1920 && height <= 1080) ? 4 : 1;
        c.turbulence = settings.turbulence;
        c.hdr = float(settings.hdr);
        c.exposure = settings.exposure;
        c.weather = settings.weather;
        XMStoreFloat3(&c.sun, XMVector3Normalize(XMVectorSet(-.44f, .32f, .84f, 0)));
        // Monotone piecewise cubics preserve clearance across scale changes.
        struct Key
        {
            double time, altitude, north, pitch, yaw, bank;
        };
        constexpr Key path[] = {{0, 600000, -180000, -29, 3, -8},
                                {5, 282000, -119000, -40, 0, -3},
                                {9, 98000, -69000, -59, -8, 9},
                                {12, 19800, -35000, -36, 3, 4},
                                {15, 4400, -18000, -18, 6, -5},
                                {17, 3350, -13700, -18, -2, -8},
                                {20, 2060, -9000, -12, -5, 4},
                                {22, 1420, -6270, -15, 7, 7},
                                {24, 640, -4280, -14, 2, -4},
                                {26, 270, -2800, -10, -9, -6},
                                {28, 175, -1900, -8, 6, 4},
                                {32, 86, -650, -9, 9, 3},
                                {35, 43, -232, -8, -4, -3},
                                {38, 16, -45, -9, 0, 0},
                                {39, 10, -11, -12, 0, 0},
                                {40, 7.72, 0, -10, 0, 0},
                                {43, 7, 4.875, -6, -9, 0},
                                {46, 7, 9.75, -3, 8, 0},
                                {48, 7, 13, 1, 12, 0}};
        int k = 0;
        while (k + 2 < int(std::size(path)) && t > path[k + 1].time)
            ++k;
        auto sample = [&](double Key::* m)
        {
            auto slope = [&](int j) { return (path[j + 1].*m - path[j].*m) / (path[j + 1].time - path[j].time); };
            auto tangent = [&](int j)
            {
                if (j == 0)
                    return slope(0);
                if (j + 1 == int(std::size(path)))
                    return slope(j - 1);
                double a = slope(j - 1), b = slope(j);
                return a * b <= 0 ? 0. : 2 * a * b / (a + b);
            };
            double dt = path[k + 1].time - path[k].time;
            double u = std::clamp((double(t) - path[k].time) / dt, 0., 1.);
            return std::lerp(path[k].*m, path[k + 1].*m, u * u * (3 - 2 * u)) +
                   dt * u * (1 - u) * ((1 - u) * tangent(k) - u * tangent(k + 1));
        };
        constexpr double rad = 3.141592653589793 / 180;
        double walk = Alpine::Ease((t - 40) * 1.8f), step = (t - 40) * 3.141592653589793 * 2;
        double x = .052 * walk * std::sin(step), z = sample(&Key::north);
        double floor = std::max(0., double(Ground(x, z)));
        double flight = std::max(sample(&Key::altitude), floor + 1.72);
        double blend = Alpine::Ease((t - 38.35f) / 1.65f);
        c.Move(x, std::lerp(flight, floor + 1.72, blend) + .031 * walk * std::sin(2 * step), z);
        float pitch = float(rad * sample(&Key::pitch) + .002 * walk * std::sin(2 * step));
        float yaw = float(rad * sample(&Key::yaw));
        c.roll = float(rad * sample(&Key::bank) + .006 * walk * std::sin(step));
        c.tanHalf = .445f + .088f * Alpine::Ease((t - 8) / 14);
        auto forward =
            XMVectorSet(std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw), 0);
        auto right = XMVector3Normalize(XMVector3Cross(XMVectorSet(0, 1, 0, 0), forward));
        XMStoreFloat3(&c.forward, forward);
        right = XMVector3Rotate(right, XMQuaternionRotationAxis(forward, c.roll));
        XMStoreFloat3(&c.right, right);
        XMStoreFloat3(&c.up, XMVector3Cross(forward, right));
        return c;
    }
    constexpr UINT ConstantCount = offsetof(Constants, x) / 4;
    ComPtr<ID3D12RootSignature> SceneRoot(ID3D12Device* device)
    {
        D3D12_ROOT_PARAMETER parameters[6]{};
        for (UINT i = 1; i <= 2; ++i)
        {
            parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
            parameters[i].Descriptor.ShaderRegister = i;
        }
        D3D12_DESCRIPTOR_RANGE ranges[3]{};
        for (UINT i = 0; i < 3; ++i)
        {
            ranges[i] = {i == 2 ? D3D12_DESCRIPTOR_RANGE_TYPE_UAV : D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1,
                         i == 2 ? 0u : 3 + i, 0, 0};
            parameters[i + 3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[i + 3].DescriptorTable = {1, &ranges[i]};
        }
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants.Num32BitValues = ConstantCount;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters = UINT(std::size(parameters));
        signature.pParameters = parameters;
        D3D12_STATIC_SAMPLER_DESC samplers[2]{};
        for (UINT i = 0; i < 2; ++i)
        {
            auto& a = samplers[i];
            a.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            a.AddressU = a.AddressV = a.AddressW =
                i ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            a.ShaderRegister = i;
            a.MaxLOD = D3D12_FLOAT32_MAX;
            a.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            a.MaxAnisotropy = 1;
        }
        signature.NumStaticSamplers = 2;
        signature.pStaticSamplers = samplers;
        ComPtr<ID3DBlob> blob;
        Check(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr),
              "Serialize Genesis root");
        ComPtr<ID3D12RootSignature> root;
        Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
              "Create Genesis root");
        return root;
    }

    ComPtr<ID3D12Resource> Buffer(ID3D12Device* device, UINT64 bytes, bool upload, bool acceleration = false)
    {
        D3D12_HEAP_PROPERTIES props{upload ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (!upload)
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> resource;
        Check(device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &d,
                                              upload         ? D3D12_RESOURCE_STATE_GENERIC_READ
                                              : acceleration ? D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE
                                                             : D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                              nullptr, IID_PPV_ARGS(&resource)),
              "Create Genesis buffer");
        return resource;
    }
    struct MovieFrame : Readback
    {
        using Readback::Readback;
        void Stream()
        {
            // Remove GPU row padding and swizzle RGBA8 to top-down BGRA8.
            const auto& image = layout.Footprint;
            const void* mapped = spark.MapBuffer(buffer.get());
            if (!mapped)
                throw std::runtime_error("Spark MapBuffer failed for completed frame readback");
            const auto* base = static_cast<const BYTE*>(mapped) + layout.Offset;
            for (UINT y = 0; y < image.Height; ++y)
            {
                const auto* row = reinterpret_cast<const uint32_t*>(base + y * image.RowPitch);
                for (UINT x = 0; x < image.Width; ++x)
                {
                    const uint32_t pixel = row[x];
                    pixels[y * image.Width + x] =
                        0xff000000u | ((pixel & 255u) << 16) | (pixel & 0xff00u) | ((pixel >> 16) & 255u);
                }
            }
            spark.UnmapBuffer(buffer.get());

            BITMAPINFOHEADER info{};
            info.biSize = sizeof(info);
            info.biWidth = static_cast<LONG>(image.Width);
            info.biHeight = -static_cast<LONG>(image.Height);
            info.biPlanes = 1;
            info.biBitCount = 32;
            info.biSizeImage = static_cast<DWORD>(pixels.size() * sizeof(uint32_t));
            BITMAPFILEHEADER header{};
            header.bfType = 0x4d42;
            header.bfOffBits = sizeof(header) + sizeof(info);
            header.bfSize = header.bfOffBits + info.biSizeImage;
            if (fwrite(&header, sizeof(header), 1, stdout) != 1 || fwrite(&info, sizeof(info), 1, stdout) != 1 ||
                fwrite(pixels.data(), info.biSizeImage, 1, stdout) != 1 || fflush(stdout))
                throw std::runtime_error("Broken capture pipe");
        }
    };
    constexpr size_t MaxVertices = World::Budget;
    struct Slot
    {
        UINT number = 0;
        std::unique_ptr<MovieFrame> capture;
        ComPtr<ID3D12Resource> vertices;
        Vertex* mapped = nullptr;
        Commands<1> commands;
        Slot(D3D12Device& spark, Texture* target) : commands(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
            vertices = Buffer(spark.GetD3D12Device(), MaxVertices * sizeof(Vertex), true);
            if (target)
                capture = std::make_unique<MovieFrame>(spark, Resource(*target));
            // Each slot stays mapped. Draw retires its GPU fence before reuse.
            D3D12_RANGE noReads{};
            void* data = nullptr;
            Check(vertices->Map(0, &noReads, &data), "Map vertex upload");
            mapped = static_cast<Vertex*>(data);
        }
        ~Slot() { vertices->Unmap(0, nullptr); }
    };
    // Inline ray queries require shader model 6.5 and DXR 1.1.
    std::vector<BYTE> Compile(const wchar_t* entry, const wchar_t* profile, const wchar_t* file = L"Genesis.hlsl")
    {
        ComPtr<IDxcUtils> utils;
        ComPtr<IDxcCompiler3> compiler;
        ComPtr<IDxcIncludeHandler> includes;
        Check(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils)), "Create DXC utilities");
        Check(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler)), "Create DXC compiler");
        Check(utils->CreateDefaultIncludeHandler(&includes), "Create DXC include handler");
        const auto directory = ExecutableDirectory();
        const auto shader = directory / file;
        LPCWSTR args[]{shader.c_str(), L"-E", entry, L"-T", profile, L"-I", directory.c_str(), L"-O3", L"-HV", L"2018"};
        ComPtr<IDxcBlobEncoding> source;
        Check(utils->LoadFile(shader.c_str(), nullptr, &source), "Load DXC source");
        DxcBuffer input{source->GetBufferPointer(), source->GetBufferSize(), DXC_CP_UTF8};
        ComPtr<IDxcResult> result;
        Check(compiler->Compile(&input, args, static_cast<UINT32>(std::size(args)), includes.Get(),
                                IID_PPV_ARGS(&result)),
              "Run DXC");
        ComPtr<IDxcBlobUtf8> diagnostics;
        Check(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&diagnostics), nullptr), "Read DXC diagnostics");
        if (diagnostics && diagnostics->GetStringLength())
            std::cerr << diagnostics->GetStringPointer() << '\n';
        HRESULT hr = E_FAIL;
        Check(result->GetStatus(&hr), "Read DXC status");
        Check(hr, "Compile Genesis.hlsl");
        ComPtr<IDxcBlob> code;
        Check(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&code), nullptr), "Read DXIL");
        const auto* bytes = static_cast<const BYTE*>(code->GetBufferPointer());
        return {bytes, bytes + code->GetBufferSize()};
    }
    void Validate(const Mesh& mesh)
    {
        if (mesh.empty() || mesh.size() % 3)
            throw std::runtime_error("Invalid triangle list");
        for (const auto& v : mesh)
        {
            if (!std::isfinite(v.p.x + v.p.y + v.p.z + v.n.x + v.n.y + v.n.z) || v.material > 31)
                throw std::runtime_error("Invalid mesh vertex");
        }
    }
} // namespace Genesis
namespace Genesis
{
    // Check the triangles passed to DXR, independently of the height sampler.
    double MeshClearance(const Mesh& mesh)
    {
        double highest = -1e9;
        for (size_t i = 0; i + 2 < mesh.size(); i += 3)
        {
            if (mesh[i].material != 0)
                continue;
            auto a = mesh[i].p, b = mesh[i + 1].p, c = mesh[i + 2].p;
            const double det = (b.z - c.z) * double(a.x - c.x) + (c.x - b.x) * double(a.z - c.z);
            if (std::abs(det) < 1.e-10)
                continue;
            double u = (-(b.z - c.z) * double(c.x) - (c.x - b.x) * double(c.z)) / det;
            double v = (-(c.z - a.z) * double(c.x) - (a.x - c.x) * double(c.z)) / det;
            if (std::min({u, v, 1 - u - v}) >= -.000001)
                highest = std::max(highest, u * a.y + v * b.y + (1 - u - v) * c.y);
        }
        return -highest;
    }

    void CheckScene()
    {
        World world;
        if (!world.Check())
            throw std::runtime_error("Tile streaming self-check failed");
        Settings original;
        original.referenceSpeed = true;
        for (UINT sec = 0; sec <= original.Duration(); ++sec)
        {
            const auto before = Camera(float(sec), 1920, 1080, original);
            const auto after = Camera(1.25f * sec, 1920, 1080, {});
            if (before.x != after.x || before.y != after.y || before.z != after.z ||
                before.roll != after.roll || before.forward.y != after.forward.y || after.time != 1.25f * sec)
                throw std::runtime_error("Flight retiming changed path or simulation clock");
        }
        double minGap = 1e9, maxGap = 0, prevZ = -1e6;
        int changes = 0;
        for (int i = 0; i < 3600; ++i)
        {
            auto c = Camera(float(i) / 60.f, 1920, 1080, {});
            double gap = c.y - std::max(0., double(Ground(c.x, c.z)));
            if (!std::isfinite(gap + c.forward.z + c.z) || gap < 1.60 || c.z <= prevZ || (i >= 3000 && gap > 1.76))
                throw std::runtime_error("Bad descent at frame " + std::to_string(i));
            if (i && std::floor(prevZ / 256) != std::floor(c.z / 256))
                ++changes;
            prevZ = c.z;
            minGap = std::min(minGap, gap);
            maxGap = std::max(maxGap, gap);
        }
        if (maxGap < 500000 || changes < 100 || prevZ < 12.8)
            throw std::runtime_error("Incomplete flight");
        std::cout << std::format("Flight 3600 samples clearance {:.3f}..{:.2f} m, {} sector changes, walk {:.2f} m\n",
                                 minGap, maxGap, changes, prevZ);
        Mesh a;
        // The same shared root corner must reconstruct in world coordinates
        // after both an orbital shift and a sub-metre translation.
        for (auto eye : {XMFLOAT3{0, 600000, -180000}, XMFLOAT3{.125f, 8.25f, -.375f}, XMFLOAT3{-.63f, 9.61f, .41f}})
        {
            world.Build(a, eye.x, eye.y, eye.z, 0, 7, true);
            double best = 1e9;
            for (auto& v : a)
                if (v.material == 0)
                    best = std::min(best, std::hypot(double(v.p.x) + eye.x, double(v.p.y) + eye.y - Ground(0, 0),
                                                     double(v.p.z) + eye.z));
            if (best > (eye.y > 1000 ? .05 : .00002))
                throw std::runtime_error("Origin landmark lost");
            std::cout << std::format("Origin reconstruction error {:.7f} m at {:.2f} m\n", best, eye.y);
        }
        // Deliberately smaller than one float ULP at 8192 m. Casting the
        // camera position to float before subtracting the tile origin fails.
        constexpr double anchor = 8192., delta = .0001;
        world.Build(a, anchor + delta, Ground(anchor, anchor) + 1.72, anchor, 0, 7, true);
        double residual = 1e9;
        for (const auto& v : a)
            if (v.material == 0 && std::abs(v.p.z) < 1.e-5)
                residual = std::min(residual, std::abs(v.p.x + delta));
        if (residual > 1.e-7)
            throw std::runtime_error("Lost sub-millimetre translation");
        std::cout << std::format("8192 m anchor 0.1 mm translation residual {:.3e} m\n", residual);
        double low = 1e9, high = 0;
        for (int f = 3000; f < 3600; f += 10)
        {
            auto c = Camera(f / 60.f, 1920, 1080, {});
            world.Build(a, c.x, c.y, c.z, c.time, 7, true);
            double gap = MeshClearance(a);
            if (!(gap > 1.48 && gap < 1.96))
                throw std::runtime_error("Trail misses rendered mesh");
            low = std::min(low, gap);
            high = std::max(high, gap);
        }
        std::cout << std::format("60 rendered trail samples {:.3f}..{:.3f} m\n", low, high);
        size_t peak = 0;
        unsigned trees = 0, buildings = 0, flowers = 0;
        for (int i = 0; i < 60; ++i)
        {
            auto c = Camera(float(i), 1920, 1080, {});
            a.clear();
            world.Build(a, c.x, c.y, c.z, c.time, 0, true);
            Validate(a);
            peak = std::max(peak, a.size());
            auto st = world.stats;
            if (a.size() > MaxVertices)
                throw std::runtime_error("Geometry budget exceeded");
            trees = std::max(trees, unsigned(st.trees));
            buildings = std::max(buildings, unsigned(st.buildings));
            flowers = std::max(flowers, unsigned(st.flowers));
            if (i == 25 || i == 33 || i == 44 || i == 55)
                std::cout << std::format("t={} pages={} resident={} LOD={}-{} generated={} evicted={} vertices={}\n", i,
                                         st.pages, st.resident, st.minLod, st.maxLod, st.generated, st.evicted,
                                         a.size());
        }
        if (!trees || !buildings || !flowers)
            throw std::runtime_error("Missing habitat");
        std::cout << std::format("Peak trees={} buildings={} flowers={}\n", trees, buildings, flowers);
        std::cout << std::format("Genesis scene check passed (60 samples, {} peak triangles)\n", peak / 3);
    }
#include "Scene.h"
#include "Images.h"
    class Renderer
    {
      public:
        Renderer(D3D12Device& spark, const Settings& o) : m_spark(spark), m_options(o)
        {
            auto* device = spark.GetD3D12Device();
            m_root = SceneRoot(device);
            m_trace.Init(device);
            m_images.Init(device, o.width, o.height);
            m_format = o.hdr == 1   ? DXGI_FORMAT_R10G10B10A2_UNORM
                       : o.hdr == 2 ? DXGI_FORMAT_R16G16B16A16_FLOAT
                                    : DXGI_FORMAT_R8G8B8A8_UNORM;
            auto cs = Compile(L"AtlasCS", L"cs_6_5");
            D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
            d.pRootSignature = m_root.Get();
            d.CS = {cs.data(), cs.size()};
            Check(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&m_compute)), "Cloud atlas");
            auto pipeline = [&](LPCWSTR vertex, LPCWSTR pixel, bool display, ComPtr<ID3D12PipelineState>& state)
            {
                auto vs = Compile(vertex, L"vs_6_5"), ps = Compile(pixel, L"ps_6_5");
                D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
                desc.pRootSignature = m_root.Get();
                desc.VS = {vs.data(), vs.size()};
                desc.PS = {ps.data(), ps.size()};
                desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                desc.RasterizerState.DepthClipEnable = TRUE;
                desc.BlendState.RenderTarget[0] = {FALSE,
                                                   FALSE,
                                                   D3D12_BLEND_ONE,
                                                   D3D12_BLEND_ZERO,
                                                   D3D12_BLEND_OP_ADD,
                                                   D3D12_BLEND_ONE,
                                                   D3D12_BLEND_ZERO,
                                                   D3D12_BLEND_OP_ADD,
                                                   D3D12_LOGIC_OP_NOOP,
                                                   D3D12_COLOR_WRITE_ENABLE_ALL};
                desc.SampleMask = UINT_MAX;
                desc.SampleDesc.Count = 1;
                desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;

                desc.NumRenderTargets = 1;

                desc.RTVFormats[0] = display ? m_format : DXGI_FORMAT_R16G16B16A16_FLOAT;
                desc.DepthStencilState.DepthEnable = FALSE;
                desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
                desc.DSVFormat = DXGI_FORMAT_UNKNOWN;
                Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state)), "Genesis pipeline");
            };
            pipeline(L"VS", L"BeautyPS", false, m_land);
            pipeline(L"VS", L"PresentPS", true, m_present);
            std::cout << std::format("Scene samples per output pixel {}\n",
                                     Camera(0, float(o.width), float(o.height), o).samples);
            if (o.count)
                m_output = Target(spark, o, false);
            for (auto& slot : m_slots)
                slot = std::make_unique<Slot>(spark, o.benchmark ? nullptr : m_output.get());
        }

        void Draw(float time, UINT number, Texture* preview = nullptr, const Constants* custom = nullptr,
                  const XMFLOAT3* velocity = nullptr, bool walking = false)
        {
            const auto start = Clock::now();
            if (!m_submitted && m_options.benchmark)
            {
                Check(m_spark.GetAdapter()->QueryInterface(IID_PPV_ARGS(&m_adapter)), "Benchmark adapter");
                m_last = Clock::now();
            }
            if (m_submitted - m_retired == m_slots.size())
                Retire();
            auto& slot = *m_slots[m_submitted % m_slots.size()];
            slot.number = number;
            auto* target = m_output ? m_output.get() : preview;
            if (!target || !target->GetRenderTargetView() || !Resource(*target) ||
                Resource(*target)->GetDesc().Format != m_format)
                throw std::runtime_error("Unexpected Spark display format");

            auto* resource = Resource(*target);
            auto values = custom ? *custom : Camera(time, float(m_options.width), float(m_options.height), m_options);
            auto* list = slot.commands.Begin();
            const bool live = preview || m_options.streamBenchmark;
            const auto build = Clock::now();
            if (live && !m_options.baseline)
                Predict(values, velocity, walking);
            m_trace.Build(list, slot, values, !live);
            const auto built = Clock::now();
            const auto& stats = m_trace.world.stats;
            m_peakResident = std::max(m_peakResident, unsigned(stats.resident));
            m_peakFallback = std::max(m_peakFallback, unsigned(stats.fallback));
            m_totalFallback += stats.fallback;
            m_totalPages += stats.pages;
            auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            auto srv = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ID3D12DescriptorHeap* heaps[] = {m_images.heap.Get()};
            list->SetDescriptorHeaps(1, heaps);
            // The periodic basis is immutable. Motion is evaluated when sampling it.
            if (!m_submitted)
            {
                list->SetComputeRootSignature(m_root.Get());
                list->SetComputeRoot32BitConstants(0, ConstantCount, &values, 0);
                list->SetComputeRootDescriptorTable(5, m_images.gpu[2]);
                list->SetPipelineState(m_compute.Get());
                list->Dispatch(64, 128, 1);
                Transition(list, m_images.atlas.Get(), uav, srv);
            }
            list->SetGraphicsRootSignature(m_root.Get());
            list->SetGraphicsRoot32BitConstants(0, ConstantCount, &values, 0);
            list->SetGraphicsRootShaderResourceView(1, slot.vertices->GetGPUVirtualAddress());
            list->SetGraphicsRootShaderResourceView(2, m_trace.top->GetGPUVirtualAddress());
            list->SetGraphicsRootDescriptorTable(3, m_images.gpu[0]);
            const D3D12_VIEWPORT viewport{0, 0, values.width, values.height, 0, 1};
            const D3D12_RECT rect{0, 0, LONG(values.width), LONG(values.height)};
            const auto view = Rtv(*target);
            Transition(list, resource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
            list->RSSetViewports(1, &viewport);
            list->RSSetScissorRects(1, &rect);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            auto hdrView = m_images.rtv->GetCPUDescriptorHandleForHeapStart();
            list->OMSetRenderTargets(1, &hdrView, FALSE, nullptr);
            list->SetPipelineState(m_land.Get());
            list->DrawInstanced(3, 1, 0, 0);

            Transition(list, m_images.radiance.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, srv);
            list->SetGraphicsRootDescriptorTable(4, m_images.gpu[1]);
            list->OMSetRenderTargets(1, &view, FALSE, nullptr);
            list->SetPipelineState(m_present.Get());
            list->DrawInstanced(3, 1, 0, 0);
            Transition(list, m_images.radiance.Get(), srv, D3D12_RESOURCE_STATE_RENDER_TARGET);
            slot.commands.timer.Mark(list);
            if (slot.capture)
            {
                Transition(list, resource, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
                slot.capture->Copy(list, resource);
                Transition(list, resource, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
            }
            else
                Transition(list, resource, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
            slot.commands.Submit();
            if (m_options.streamBenchmark || m_options.Profiling())
            {
                // Keep the established six-column presentation CSV and GPU samples unchanged.
                // Live profiles use the one-based CSV frame index. Offscreen IDs match --benchmark.
                const double interval = m_submitted
                                            ? std::chrono::duration<double, std::milli>(start - m_lastStart).count()
                                            : 0.;
                const double buildMs = std::chrono::duration<double, std::milli>(built - build).count();
                std::cout << std::format(
                    "stream id={} pages={} resident={} fallback={} hits={} prefetched={} queued={} cache={} "
                    "generated={} evicted={} vertices={} trees={} buildings={} flowers={} culled={} "
                    "build_ms={:.6f} spare_bytes={} interval_ms={:.6f}\n",
                    preview ? number + 1 : number, stats.pages, stats.resident, stats.fallback, stats.hits,
                    stats.prefetched, stats.queued, stats.cache, stats.generated, stats.evicted, stats.vertices,
                    stats.trees, stats.buildings, stats.flowers, stats.culled, buildMs, stats.spareBytes, interval);
                m_lastStart = start;
            }
            ++m_submitted;
        }

        void Finish()
        {
            while (m_retired < m_submitted)
                Retire();
            if (m_options.count && m_retired != m_options.count)
                throw std::runtime_error("Incomplete capture");
            if (m_retired)
                std::cout << std::format(
                    "Stream page draws={} coarse={} peak coarse={} peak resident={} generated={} evicted={}\n",
                    m_totalPages, m_totalFallback, m_peakFallback, m_peakResident, m_trace.world.stats.generated,
                    m_trace.world.stats.evicted);
            if (m_retired)
                std::cout << std::format("Completed {} frames, GPU draw {:.3f} ms/frame\n", m_retired,
                                         m_gpuMs / m_retired);
        }

      private:
        void Predict(const Constants& c, const XMFLOAT3* velocity, bool walking)
        {
            // Closely spaced near samples catch short-lived edge stitch variants. Farther
            // samples give the worker time to build the expensive harbour and forest pages.
            constexpr std::array leads{1, 2, 3, 4, 6, 9, 14, 21};
            static_assert(leads.size() == World::ForecastSteps);
            for (int lead : leads)
            {
                const double dt = lead / 60.;
                if (!velocity)
                {
                    const auto future = Camera(float(std::fmod(c.time + dt, double(m_options.Duration()))), c.width, c.height, m_options);
                    m_trace.world.Predict(future.x, future.y, future.z);
                }
                else
                {
                    const double x = c.x + dt * velocity->x, z = c.z + dt * velocity->z;
                    const double ground = std::max(0., Ground(x, z));
                    const double y = walking ? ground + 1.72 : std::max(ground + 1., c.y + dt * velocity->y);
                    m_trace.world.Predict(x, y, z);
                    if (velocity->x == 0 && velocity->y == 0 && velocity->z == 0)
                        break;
                }
            }
        }

        void Retire()
        {
            auto& slot = *m_slots[m_retired % m_slots.size()];
            slot.commands.Complete();
            Check(m_spark.GetD3D12Device()->GetDeviceRemovedReason(), "GPU execution");
            const auto gpu = slot.commands.timer.ReadMilliseconds(1)[0];
            m_gpuMs += gpu;
            if (m_options.benchmark)
            {
                auto now = Clock::now();
                const double elapsed = std::chrono::duration<double, std::milli>(now - m_last).count();
                m_last = now;
                DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                Check(m_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info), "Benchmark memory");
                std::cout << std::format("sample id={} gpu_ms={:.4f} retire_ms={:.6f} local_bytes={} budget_bytes={}\n",
                                         slot.number, gpu, elapsed, info.CurrentUsage, info.Budget);
            }
            if (m_options.count && slot.number != m_options.Frame(m_retired))
                throw std::runtime_error("Unexpected frame ID");
            if (slot.capture)
            {
                const auto name = std::format("frame-{:05}.bmp", slot.number);
                if (m_options.pipe)
                    slot.capture->Stream();
                else
                    slot.capture->Save(m_options.directory / name);
                if (m_options.proof || !m_retired || (m_retired + 1) % m_options.fps == 0 ||
                    m_retired + 1 == m_options.count)
                    std::cout << std::format("{} {}/{}\n", name, m_retired + 1, m_options.count) << std::flush;
            }
            ++m_retired;
        }
        unsigned m_peakResident = 0, m_peakFallback = 0;
        uint64_t m_totalFallback = 0, m_totalPages = 0;
        Clock::time_point m_last, m_lastStart;
        ComPtr<IDXGIAdapter3> m_adapter;
        D3D12Device& m_spark;
        const Settings& m_options;

        ComPtr<ID3D12RootSignature> m_root;
        ComPtr<ID3D12PipelineState> m_land, m_compute, m_present;
        Images m_images;
        DXGI_FORMAT m_format{};
        Trace m_trace;
        std::unique_ptr<Texture> m_output;
        std::array<std::unique_ptr<Slot>, 3> m_slots;
        UINT m_submitted = 0, m_retired = 0;
        double m_gpuMs = 0;
    };

    // Block on a local high-resolution timer without changing system timer resolution.
    // Carry deadlines across short wake-up errors, but never repay a hitch in a burst.
    class FramePacer
    {
      public:
        explicit FramePacer(UINT fps)
        {
            if (!fps)
                return;
            m_period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1. / fps));
#ifdef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
            m_timer.reset(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                 TIMER_MODIFY_STATE | SYNCHRONIZE));
#endif
            std::cout << "frame timer=" << (m_timer ? "high-resolution" : "sleep_until") << '\n';
        }

        Clock::time_point Wait()
        {
            auto now = Clock::now();
            if (m_period == Clock::duration::zero())
                return now;
            if (now < m_deadline)
            {
                using Tick = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;
                LARGE_INTEGER due{};
                due.QuadPart = -std::chrono::ceil<Tick>(m_deadline - now).count();
                if (!m_timer || !SetWaitableTimer(m_timer.get(), &due, 0, nullptr, nullptr, FALSE) ||
                    WaitForSingleObject(m_timer.get(), INFINITE) != WAIT_OBJECT_0)
                    std::this_thread::sleep_until(m_deadline);
                now = Clock::now();
            }
            if (now - m_deadline > m_period / 8)
                m_deadline = now;
            m_deadline += m_period;
            return now;
        }

      private:
        std::unique_ptr<void, decltype(&CloseHandle)> m_timer{nullptr, &CloseHandle};
        Clock::duration m_period{};
        Clock::time_point m_deadline{};
    };

    void Offscreen(Renderer& renderer, const Settings& opts)
    {
        if (opts.streamBenchmark)
            std::cout << std::format("stream policy={} start={} count={} target_fps={}\n",
                                     opts.baseline ? "demand" : "predictive", opts.start, opts.count, opts.fps);
        FramePacer pacer(opts.streamBenchmark ? opts.fps : 0);
        const auto begin = Clock::now();
        for (UINT i = 0; i < opts.count; ++i)
        {
            if (opts.streamBenchmark)
                pacer.Wait();
            const UINT frame = opts.Frame(i);
            renderer.Draw(float(frame) / float(opts.fps), frame);
        }
        renderer.Finish();
        const double elapsed = std::chrono::duration<double>(Clock::now() - begin).count();
        std::cout << std::format("capture={} wall_s={:.4f} submitted_fps={:.2f}\n", !opts.benchmark, elapsed,
                                 opts.count / elapsed);
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM key, LPARAM data)
    {
        if (message == WM_CLOSE || (message == WM_KEYDOWN && key == VK_ESCAPE))
        {
            PostQuitMessage(0);
            return 0;
        }
        if (message == WM_DISPLAYCHANGE || message == WM_SETTINGCHANGE || message == WM_MOVE)
            SetWindowLongPtrW(window, GWLP_USERDATA, 1);
        return DefWindowProcW(window, message, key, data);
    }

    void Preview(D3D12Device& spark, Renderer& renderer, const Settings& opts)
    {
        SetProcessDPIAware();
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"Genesis";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        HWND window = CreateWindowExW(
            0, wc.lpszClassName,
            L"Genesis | F free camera | WASD / QE move | Arrows look | ZX bank | G clouds | L atmosphere "
            L"| T city | B forest | V walk | R reset | Esc exit",
            style, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr,
            wc.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Window creation failed");
        Spark::RHI::RHISwapChainDesc desc{window, opts.width, opts.height};
        desc.vsync = !opts.uncapped;
        if (opts.hdr == 1)
            desc.format = Spark::RHI::PixelFormat::R10G10B10A2_UNORM;
        if (opts.hdr == 2)
            desc.format = Spark::RHI::PixelFormat::R16G16B16A16_FLOAT;
        auto chain = spark.CreateSwapChain(desc);
        if (!chain)
            throw std::runtime_error("Spark could not create a swap chain");

        auto* dxgi = static_cast<Spark::RHI::D3D12::D3D12SwapChain*>(chain.get())->GetDXGISwapChain();
        ConfigureHDR(dxgi, opts.hdr);
        std::ofstream profile;
        ComPtr<IDXGIAdapter3> adapter;
        const bool profiling = opts.Profiling();
        const bool wholeFlight = profiling && !opts.profileCount;
        if (profiling)
        {
            profile.exceptions(std::ios::failbit | std::ios::badbit);
            profile.open(opts.profile, std::ios::noreplace);
            profile << "frame,interval_ms,submit_ms,present_ms,local_bytes,budget_bytes\n";
            Check(spark.GetAdapter()->QueryInterface(IID_PPV_ARGS(&adapter)), "Profile adapter");
            std::cout << std::format("live pacing={} vsync={} full_flight={}\n",
                                     opts.uncapped ? "uncapped" : opts.legacyPacing ? "legacy" : "60hz",
                                     desc.vsync, wholeFlight);
        }
        FramePacer pacer(opts.uncapped || opts.legacyPacing ? 0 : opts.fps);
        ShowWindow(window, profiling ? SW_SHOWNOACTIVATE : SW_SHOW);
        auto start = Clock::now();
        UINT frame = 0;
        bool completed = false;
        MSG message{};
        auto wav = ExecutableDirectory() / L"Genesis.wav";
        auto restart = [&]
        {
            if (!profiling &&
                !PlaySoundW(wav.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT))
                std::cerr << "Missing Genesis.wav\n";
            start = Clock::now();
        };
        restart();
        auto last = start, previous = start;
        bool freeCam = false;
        bool walking = false;
        UINT toggles = 0;
        XMFLOAT3 position{};
        float yaw = 0, pitch = 0, bank = 0, fov = .47f;
        while (message.message != WM_QUIT)
        {
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (!wholeFlight && message.message == WM_KEYDOWN && !(message.lParam & (1u << 30)))
                {
                    if (message.wParam == 'R')
                    {
                        restart();
                        freeCam = false;
                        walking = false;
                        toggles = 0;
                    }
                    if (message.wParam == 'G')
                        toggles ^= 8;
                    if (message.wParam == 'L')
                        toggles ^= 16;
                    if (message.wParam == 'T')
                        toggles ^= 1;
                    if (message.wParam == 'B')
                        toggles ^= 2;
                    if (message.wParam == 'V')
                    {
                        if (!freeCam || Ground(position.x, position.z) < .25)
                        {
                            position = {0, float(Ground(0, 0) + 1.72), 0};
                            yaw = 0;
                            pitch = -.1f;
                            bank = 0;
                            freeCam = true;
                        }
                        walking = !walking;
                    }
                    if (message.wParam == 'F')
                    {
                        freeCam = !freeCam;
                        walking = false;
                        const auto shot =
                            Camera(float(std::fmod(std::chrono::duration<double>(Clock::now() - start).count(), double(FlightSeconds))),
                                   float(opts.width), float(opts.height), opts);
                        position = shot.eye;
                        bank = shot.roll;
                        fov = shot.tanHalf;
                        yaw = std::atan2(shot.forward.x, shot.forward.z);
                        pitch = std::asin(shot.forward.y);
                    }
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
                continue;
            }
            if (IsIconic(window))
            {
                if (wholeFlight)
                    break; // A minimized window skips the tour. Reject incomplete full-flight profiles.
                WaitMessage();
                continue;
            }
            if (opts.hdr && GetWindowLongPtrW(window, GWLP_USERDATA))
            {
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                renderer.Finish();
                ConfigureHDR(dxgi, opts.hdr);
            }
            const auto now = Clock::now();
            const double elapsed = std::chrono::duration<double>(now - start).count();
            if (wholeFlight && elapsed >= FlightSeconds)
            {
                completed = true;
                break;
            }
            const float time = float(std::fmod(elapsed, double(FlightSeconds)));
            auto custom = Camera(time, float(opts.width), float(opts.height), opts);
            float dt = std::min(.05f, std::chrono::duration<float>(now - last).count());
            last = now;
            custom.flags ^= toggles;
            XMFLOAT3 velocity{};
            if (freeCam)
            {
                auto held = [&](int k)
                { return GetForegroundWindow() == window && (GetKeyState(k) & 0x8000) ? 1.f : 0.f; };
                yaw += dt * 1.3f * (held(VK_RIGHT) - held(VK_LEFT));
                pitch = std::clamp(pitch + dt * 1.3f * (held(VK_UP) - held(VK_DOWN)), -1.52f, 1.52f);
                auto f =
                    XMVectorSet(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch), 0);
                auto r = XMVectorSet(std::cos(yaw), 0, -std::sin(yaw), 0);
                bank += dt * 1.4f * (held('X') - held('Z'));
                r = XMVector3Rotate(r, XMQuaternionRotationAxis(f, bank));
                auto v = XMVectorAdd(XMVectorScale(f, held('W') - held('S')), XMVectorScale(r, held('D') - held('A')));
                v = XMVectorAdd(v, XMVectorScale(XMVector3Cross(f, r), held('E') - held('Q')));
                const auto oldPosition = position;
                const float speed = TravelRate * (walking ? 1.65f : std::max(6.f, position.y * .67f));
                XMStoreFloat3(&position, XMVectorAdd(XMLoadFloat3(&position),
                                                     XMVectorScale(v, dt * speed * (1 + 3 * held(VK_SHIFT)))));
                position.x = std::clamp(position.x, -160000.f, 160000.f);
                position.z = std::clamp(position.z, -220000.f, 160000.f);
                if (walking && Ground(position.x, position.z) < .25)
                    position = oldPosition;
                float floor = std::max(0.f, float(Ground(position.x, position.z)));
                // Keep exploration above the far-field height envelope outside the playable island.
                float radius = std::hypot(position.x, position.z);
                if (!walking)
                    floor = std::max(floor, 4600 * Alpine::Ease((radius - 16600) / 3600));
                position.y = walking ? floor + 1.72f : std::clamp(position.y, floor + 1.f, 800000.f);
                if (dt > 0)
                    XMStoreFloat3(&velocity, XMVectorScale(XMVectorSubtract(XMLoadFloat3(&position),
                                                                         XMLoadFloat3(&oldPosition)),
                                                           1.f / dt));
                custom.Move(position.x, position.y, position.z);
                custom.tanHalf = fov;
                XMStoreFloat3(&custom.forward, f);
                XMStoreFloat3(&custom.right, r);
                XMStoreFloat3(&custom.up, XMVector3Cross(f, r));
            }
            const auto submit = Clock::now();
            renderer.Draw(time, frame++, chain->GetBackBuffer(), &custom, freeCam ? &velocity : nullptr, walking);
            const auto submitted = Clock::now();
            // Pace Present after submission so variable forest assembly costs consume
            // idle time while the GPU runs. Only interval_ms includes the timer wait.
            const auto present = pacer.Wait();
            if (!chain->Present(desc.vsync))
                throw std::runtime_error("Spark presentation failed");
            if (profiling)
            {
                const auto end = Clock::now();
                DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                Check(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info), "VRAM usage");
                auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
                profile << std::format("{},{:.5f},{:.5f},{:.5f},{},{}\n", frame, ms(end - previous),
                                       ms(submitted - submit), ms(end - present), info.CurrentUsage, info.Budget);
                previous = end;
                if (frame == opts.profileCount)
                {
                    completed = true;
                    break;
                }
            }
        }
        renderer.Finish();
        if (profile.is_open())
            profile.close();
        if (profiling && (!completed || !frame))
            throw std::runtime_error("Live profile interrupted before all frames were presented");
        if (!profiling)
            PlaySoundW(nullptr, nullptr, 0);
        chain.reset();
        DestroyWindow(window);
    }
} // namespace Genesis

int wmain(int argc, wchar_t** argv)
{
    try
    {
        using namespace Genesis;
        const auto start = Clock::now();
        const auto options = Parse(argc, argv);
        if (options.pipe)
        {
            std::cout.rdbuf(std::cerr.rdbuf());
            if (_setmode(_fileno(stdout), _O_BINARY) < 0)
                throw std::runtime_error("Binary stdout required");
        }
        D3D12Device spark;
        Spark::RHI::RHIDeviceDesc desc;
        desc.applicationName = "Genesis";
        desc.preferredBackend = Spark::RHI::GraphicsBackend::D3D12;
        if (!spark.Initialize(desc) || !spark.GetAdapter() || !spark.GetDirectQueue())
            throw std::runtime_error("Spark D3D12 initialization failed");
        DXGI_ADAPTER_DESC1 adapter{};
        Check(spark.GetAdapter()->GetDesc1(&adapter), "Read adapter details");
        std::cout << spark.GetDeviceInfo() << std::flush;
        if (spark.IsSoftwareDevice() || (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            throw std::runtime_error("Genesis requires hardware D3D12, software adapter rejected");
        if (options.checkScene)
        {
            CheckScene();
            return 0;
        }
        Renderer renderer(spark, options);
        const double setup = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << std::format("{}x{} quality {}  startup {:.3f} s\n", options.width, options.height, options.quality,
                                 setup)
                  << std::flush;
        if (options.count)
            Offscreen(renderer, options);
        else
            Preview(spark, renderer, options);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Genesis: " << error.what() << '\n';
        return 1;
    }
}
