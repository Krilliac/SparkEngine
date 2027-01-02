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
#include <cstring>
#include "../../SparkEngine/Source/Engine/Cinematic/EnvironmentPreset.h"
#include <dxgi1_4.h>
namespace Abyss
{
    using namespace CinderDX12;
    using Clock = std::chrono::steady_clock;
    constexpr std::array ProofSeconds{1u, 5u, 9u, 13u, 17u, 21u, 25u, 27u, 32u, 35u, 41u, 45u, 47u};
    struct Settings : Options
    {
        bool proof = false, checkScene = false, native = false;
        UINT flags = 0, profileCount = 0;
        fs::path profile;
        float turbulence = 1, exposure = 1, weather = .12f;
        bool pipe = false;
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
            else if (arg == L"--no-fish")
                o.flags |= 1;
            else if (arg == L"--no-giant")
                o.flags |= 2;
            else if (arg == L"--no-vents")
                o.flags |= 4;
            else if (arg == L"--no-caustics")
                o.flags |= 8;
            else if (arg == L"--no-failure")
                o.flags |= 16;
            else if (arg == L"--no-snow")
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
        if (mode == L"--live-profile" && args.size() == 3)
        {
            o.profile = args[1];
            if (o.profile.empty() || fs::exists(o.profile))
                throw std::invalid_argument("Use a new live profile CSV path");
            o.profileCount = read(2, 60, 6000);
            o.native = true;
            o.width = 1280;
            o.height = 720;
            return o;
        }
        if (o.hdr)
            throw std::invalid_argument("HDR requires a live display");
        o.pipe = mode == L"--pipe";
        o.benchmark = mode == L"--benchmark";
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
            o.start = read(offset, 0, 48 * o.fps - 1);
            o.count = read(offset + 1, 1, 48 * o.fps - o.start);
            o.width = read(offset + 3, 1, 8192);
            o.height = read(offset + 4, 1, 8192);
            if (args.size() == offset + 6)
                o.quality = read(offset + 5, 1, 1);
        }
        else
            throw std::invalid_argument(
                "Abyss [--proof DIR | (--capture DIR | --benchmark) START COUNT FPS WIDTH HEIGHT [1]]");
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
    };
    static_assert(sizeof(Constants) == 112 && sizeof(Vertex) == 32);
    Constants Camera(float t, float width, float height, const Settings& settings)
    {
        Constants c{};
        c.time = t;
        c.width = width;
        c.height = height;
        c.aspect = width / height;
        c.flags = settings.flags;
        c.samples = (!settings.native && width <= 1920 && height <= 1080) ? 4 : 1;
        c.turbulence = settings.turbulence;
        c.hdr = float(settings.hdr);
        c.exposure = settings.exposure;
        c.weather = settings.weather;
        c.sun = {-.37f, .8f, .47f};
        // Continuous Hermite track. Tangents use the neighbouring keys' time span.
        struct Key
        {
            float time, depth, distance, pitch;
        };
        constexpr Key keys[] = {{0, 3, 0, -.12f},     {6, 6, 13, -.22f},   {10, 8, 22, -.42f},  {14, 17, 34, -1.26f},
                                {20, 46, 48, -1.35f}, {25, 67, 60, -.70f}, {29, 77, 69, -.33f}, {32, 79, 75, -.04f},
                                {35, 80, 80, .045f},  {40, 81, 86, .08f},  {48, 82, 90, .06f}};
        int k = 0;
        while (k + 2 < int(std::size(keys)) && t > keys[k + 1].time)
            ++k;
        auto a = keys[std::max(0, k - 1)], b = keys[k], d = keys[k + 1],
             e = keys[std::min(k + 2, int(std::size(keys)) - 1)];
        float dt = d.time - b.time, u = std::clamp((t - b.time) / dt, 0.f, 1.f);
        auto spline = [&](float Key::* m)
        {
            return std::lerp(b.*m, d.*m, u * u * (3 - 2 * u)) +
                   dt * u * (1 - u) *
                       ((1 - u) * (d.*m - a.*m) / (d.time - a.time) - u * (e.*m - b.*m) / (e.time - b.time));
        };
        float failure = (settings.flags & 16) ? 0.f : std::clamp((t - 45.6f) * 3.f, 0.f, 1.f);
        c.roll = .036f * std::sin(.47f * t) + failure * (.19f * (t - 45.6f) + .048f * std::sin(31 * t));
        c.eye = {.83f * std::sin(t * .27f), -spline(&Key::depth) + .14f * std::sin(1.1f * t), spline(&Key::distance)};
        float look = spline(&Key::pitch) + failure * .07f * std::sin(19 * t);
        XMFLOAT3 target{c.eye.x + .063f * std::sin(.51f * t), c.eye.y + look, c.eye.z + 1};
        target.x += .39f * std::exp(-.32f * (t - 39) * (t - 39));
        c.tanHalf = .522f;
        auto forward = XMVector3Normalize(XMVectorSubtract(XMLoadFloat3(&target), XMLoadFloat3(&c.eye)));
        auto right = XMVector3Normalize(XMVector3Cross(XMVectorSet(0, 1, 0, 0), forward));
        XMStoreFloat3(&c.forward, forward);
        right = XMVector3Rotate(right, XMQuaternionRotationAxis(forward, c.roll));
        XMStoreFloat3(&c.right, right);
        XMStoreFloat3(&c.up, XMVector3Cross(forward, right));
        return c;
    }
    constexpr UINT ConstantCount = sizeof(Constants) / 4;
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
              "Serialize Abyss root");
        ComPtr<ID3D12RootSignature> root;
        Check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
              "Create Abyss root");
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
              "Create Abyss buffer");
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
    constexpr size_t MaxVertices = 1600000;
    struct Slot
    {
        UINT number = 0;
        std::unique_ptr<MovieFrame> capture;
        ComPtr<ID3D12Resource> vertices;
        Commands<1> commands;
        Slot(D3D12Device& spark, Texture* target) : commands(spark.GetD3D12Device(), spark.GetDirectQueue())
        {
            vertices = Buffer(spark.GetD3D12Device(), MaxVertices * sizeof(Vertex), true);
            if (target)
                capture = std::make_unique<MovieFrame>(spark, Resource(*target));
        }
    };
    // Inline ray queries require shader model 6.5 and DXR 1.1.
    std::vector<BYTE> Compile(const wchar_t* entry, const wchar_t* profile, const wchar_t* file = L"Abyss.hlsl")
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
        Check(hr, "Compile Abyss.hlsl");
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
} // namespace Abyss
#include "Reef.h"
#include "Life.h"
namespace Abyss
{
    constexpr size_t SceneBudget = MaxVertices;
    void BuildMoving(Mesh& out, float t, unsigned flags, const XMFLOAT3* eye = nullptr)
    {
        out.clear();
        out.reserve(SceneBudget);
        Reef(out, t, flags);
        Life(out, t, flags);
        // Drifting plankton and shell fragments occupy world positions across the dive.
        using namespace Alpine;
        Model m{out, {}};
        for (unsigned i = 0; i < 14200; ++i)
        {
            unsigned k = i * 47;
            float z = Sample(k + 2) * 121.f - 4;
            float y = -std::clamp(1.65f * (z - 23), 0.f, 79.f) - 5.f + 36 * (Sample(k + 1) - .5f);
            V p{(Sample(k) - .5f) * 42 + std::sin(.65f * t + k % 177) * .3f, y - .043f * t,
                z + .24f * std::cos(.72f * t + k % 177)};
            if ((flags & 32) || p.y > -.1f)
                p.y = -180;
            float r = .006f + .023f * Sample(k + 3);
            // Suppress near particles before tracing. Even a transparent-looking
            // opaque DXR hit would otherwise eclipse the water behind it.
            if (eye)
            {
                V delta = p - *eye;
                const float d2 = delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
                if (d2 < 1.f)
                    p.y = -180;
                else
                    r *= std::max(.01f, Ease((d2 - 1.f) / 10.f));
            }
            m.Tri(p - X * r - Y * r, p + X * r - Y * r, p + Y * r, {Finish(30), i % 13 == 0 ? 0x32ffefU : 0xb9d9dfU});
        }
        if (out.size() > SceneBudget)
            throw std::runtime_error("Scene over budget");
    }
    void CheckScene()
    {
        Mesh a, b;
        float minGap = 100, closest = 200, maxGape = 0;
        for (int frame = 0; frame < 2880; ++frame)
        {
            float t = frame / 60.f;
            auto e = Camera(t, 1920, 1080, {}).eye;
            float gap = e.y - Seabed(e.x, e.z);
            if (!std::isfinite(gap) || gap < 1 || e.y > -.2f)
                throw std::runtime_error("Outside water column");
            minGap = std::min(minGap, gap);
            if (t >= 35)
            {
                const auto p = Fauna::Mouth(t);
                float distance = std::hypot(p.x - e.x, p.y - e.y, p.z - e.z);
                if (!std::isfinite(distance))
                    throw std::runtime_error("Bad trajectory");
                closest = std::min(closest, distance);
                maxGape = std::max(maxGape, Fauna::Gape(t));
            }
        }
        if (closest > 4 || maxGape < .55f)
            throw std::runtime_error("Encounter missing");
        std::cout << std::format("Dive 2880 samples, floor clearance {:.3f} m, encounter {:.3f} m, gape {:.3f}\n",
                                 minGap, closest, maxGape);
        // A seek must recover the same shoal pose, with coherent, moving schools.
        for (int school = 0; school < 3; ++school)
        {
            float t = school == 0 ? 2.f : school == 1 ? 9.f : 29.f;
            using namespace Alpine;
            V centre{}, velocity{};
            for (int j = 0; j < 72; ++j)
            {
                auto f = Fauna::FishAt(72 * school + j, t);
                centre = centre + f.p * (1.f / 72);
                velocity = velocity + f.v * (1.f / 72);
            }
            float spread = 0;
            for (int j = 0; j < 72; ++j)
            {
                auto f = Fauna::FishAt(72 * school + j, t);
                V delta = f.p - centre;
                spread += std::hypot(delta.x, delta.y, delta.z) / 72;
            }
            float speed = std::hypot(velocity.x, velocity.y, velocity.z);
            if (!std::isfinite(spread + speed) || spread < .2f || spread > 25 || speed < .01f)
                throw std::runtime_error("Invalid shoal");
            std::cout << std::format("School {} mean radius {:.2f} m, group speed {:.2f} m/s\n", school, spread, speed);
        }
        size_t count = 0;
        for (int i = 0; i < 48; ++i)
        {
            auto c = Camera(float(i), 1920, 1080, {});
            BuildMoving(a, float(i), 0, &c.eye);
            for (size_t j = a.size(); j && a[j-1].material == 30; --j)
            {
                auto p = a[j-1].p;
                if (std::hypot(p.x-c.eye.x, p.y-c.eye.y, p.z-c.eye.z) < .99f)
                    throw std::runtime_error("Near particle eclipses scene");
            }
            Validate(a);
            if (i && count != a.size())
                throw std::runtime_error("Topology changed");
            count = a.size();
            if (!std::isfinite(c.forward.x + c.forward.y + c.forward.z) || c.eye.y >= 0)
                throw std::runtime_error("Bad dive path");
            if (i == 5 || i == 27 || i == 35)
            {
                BuildMoving(b, float(i), i == 5 ? 1 : i == 27 ? 4 : 2, &c.eye);
                if (b.size() != count || !memcmp(a.data(), b.data(), count * sizeof(Vertex)))
                    throw std::runtime_error("Control absent");
                BuildMoving(b, float(i), 0, &c.eye);
                if (b.size() != count || memcmp(a.data(), b.data(), count * sizeof(Vertex)))
                    throw std::runtime_error("Replay mismatch");
            }
        }
        std::cout << std::format("Abyss scene check passed (48 samples, {} moving triangles)\n", count / 3);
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
            auto cs = Compile(L"CausticsCS", L"cs_6_5");
            D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
            d.pRootSignature = m_root.Get();
            d.CS = {cs.data(), cs.size()};
            Check(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&m_compute)), "Water refraction");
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
                Check(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state)), "Abyss pipeline");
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

        void Draw(float time, UINT number, Texture* preview = nullptr, const Constants* custom = nullptr)
        {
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
            m_trace.Build(list, slot, values);
            auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            auto srv = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            ID3D12DescriptorHeap* heaps[] = {m_images.heap.Get()};
            list->SetDescriptorHeaps(1, heaps);
            list->SetComputeRootSignature(m_root.Get());
            list->SetComputeRoot32BitConstants(0, ConstantCount, &values, 0);
            list->SetComputeRootDescriptorTable(5, m_images.gpu[2]);
            list->SetPipelineState(m_compute.Get());
            list->Dispatch(64, 128, 1);
            Transition(list, m_images.caustics.Get(), uav, srv);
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
            Transition(list, m_images.caustics.Get(), srv, uav);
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
            ++m_submitted;
        }

        void Finish()
        {
            while (m_retired < m_submitted)
                Retire();
            if (m_options.count && m_retired != m_options.count)
                throw std::runtime_error("Incomplete capture");
            if (m_retired)
                std::cout << std::format("Completed {} frames, GPU draw {:.3f} ms/frame\n", m_retired,
                                         m_gpuMs / m_retired);
        }

      private:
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
        Clock::time_point m_last;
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

    void Offscreen(Renderer& renderer, const Settings& opts)
    {
        const auto begin = Clock::now();
        for (UINT i = 0; i < opts.count; ++i)
        {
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
        wc.lpszClassName = L"Abyss";
        wc.lpfnWndProc = WindowProc;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        if (!RegisterClassW(&wc))
            throw std::runtime_error("Window registration failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
        RECT rect{0, 0, static_cast<LONG>(opts.width), static_cast<LONG>(opts.height)};
        AdjustWindowRect(&rect, style, FALSE);
        HWND window =
            CreateWindowExW(0, wc.lpszClassName,
                            L"Abyss | F free camera | WASD / QE move | Arrows look | ZX bank | G fish | L giant "
                            L"| T vents | B caustics | R reset | Esc exit",
                            style, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                            nullptr, nullptr, wc.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Window creation failed");
        Spark::RHI::RHISwapChainDesc desc{window, opts.width, opts.height};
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
        if (opts.profileCount)
        {
            profile.exceptions(std::ios::failbit | std::ios::badbit);
            profile.open(opts.profile, std::ios::noreplace);
            profile << "frame,interval_ms,submit_ms,present_ms,local_bytes,budget_bytes\n";
            Check(spark.GetAdapter()->QueryInterface(IID_PPV_ARGS(&adapter)), "Profile adapter");
        }
        ShowWindow(window, opts.profileCount ? SW_SHOWNOACTIVATE : SW_SHOW);
        auto start = Clock::now();
        UINT frame = 0;
        MSG message{};
        auto wav = ExecutableDirectory() / L"Abyss.wav";
        auto restart = [&]
        {
            if (!opts.profileCount &&
                !PlaySoundW(wav.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_LOOP | SND_NODEFAULT))
                std::cerr << "Missing Abyss.wav\n";
            start = Clock::now();
        };
        restart();
        auto last = start, previous = start;
        bool freeCam = false;
        UINT toggles = 0;
        XMFLOAT3 position{};
        float yaw = 0, pitch = 0, bank = 0, fov = .47f;
        while (message.message != WM_QUIT)
        {
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == WM_KEYDOWN && !(message.lParam & (1u << 30)))
                {
                    if (message.wParam == 'R')
                    {
                        restart();
                        freeCam = false;
                        toggles = 0;
                    }
                    if (message.wParam == 'G')
                        toggles ^= 1;
                    if (message.wParam == 'L')
                        toggles ^= 2;
                    if (message.wParam == 'T')
                        toggles ^= 4;
                    if (message.wParam == 'B')
                        toggles ^= 8;
                    if (message.wParam == 'F')
                    {
                        freeCam = !freeCam;
                        const auto shot =
                            Camera(float(std::fmod(std::chrono::duration<double>(Clock::now() - start).count(), 48.)),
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
                WaitMessage();
                continue;
            }
            if (opts.hdr && GetWindowLongPtrW(window, GWLP_USERDATA))
            {
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                renderer.Finish();
                ConfigureHDR(dxgi, opts.hdr);
            }
            const float time = float(std::fmod(std::chrono::duration<double>(Clock::now() - start).count(), 48.));
            auto custom = Camera(time, float(opts.width), float(opts.height), opts);
            const auto now = Clock::now();
            float dt = std::min(.05f, std::chrono::duration<float>(now - last).count());
            last = now;
            custom.flags ^= toggles;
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
                XMStoreFloat3(&position, XMVectorAdd(XMLoadFloat3(&position),
                                                     XMVectorScale(v, dt * (5.f + 20.f * held(VK_SHIFT)))));
                position.x = std::clamp(position.x, -46.f, 46.f);
                position.z = std::clamp(position.z, -12.f, 122.f);
                position.y = std::clamp(position.y, std::min(-.55f, Seabed(position.x, position.z) + .55f), -.45f);
                custom.eye = position;
                custom.tanHalf = fov;
                XMStoreFloat3(&custom.forward, f);
                XMStoreFloat3(&custom.right, r);
                XMStoreFloat3(&custom.up, XMVector3Cross(f, r));
            }
            const auto submit = Clock::now();
            renderer.Draw(time, frame++, chain->GetBackBuffer(), &custom);
            const auto present = Clock::now();
            if (!chain->Present(true))
                throw std::runtime_error("Spark presentation failed");
            if (opts.profileCount)
            {
                const auto end = Clock::now();
                DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                Check(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info), "VRAM usage");
                auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
                profile << std::format("{},{:.5f},{:.5f},{:.5f},{},{}\n", frame, ms(end - previous),
                                       ms(present - submit), ms(end - present), info.CurrentUsage, info.Budget);
                previous = end;
                if (frame == opts.profileCount)
                    break;
            }
        }
        renderer.Finish();
        if (profile.is_open())
            profile.close();
        if (opts.profileCount && frame != opts.profileCount)
            throw std::runtime_error("Live profile interrupted before all frames were presented");
        if (!opts.profileCount)
            PlaySoundW(nullptr, nullptr, 0);
        chain.reset();
        DestroyWindow(window);
    }
} // namespace Abyss

int wmain(int argc, wchar_t** argv)
{
    try
    {
        using namespace Abyss;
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
        desc.applicationName = "Abyss";
        desc.preferredBackend = Spark::RHI::GraphicsBackend::D3D12;
        if (!spark.Initialize(desc) || !spark.GetAdapter() || !spark.GetDirectQueue())
            throw std::runtime_error("Spark D3D12 initialization failed");
        DXGI_ADAPTER_DESC1 adapter{};
        Check(spark.GetAdapter()->GetDesc1(&adapter), "Read adapter details");
        std::cout << spark.GetDeviceInfo() << std::flush;
        if (spark.IsSoftwareDevice() || (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            throw std::runtime_error("Abyss requires hardware D3D12, software adapter rejected");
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
        std::cerr << "Abyss: " << error.what() << '\n';
        return 1;
    }
}
