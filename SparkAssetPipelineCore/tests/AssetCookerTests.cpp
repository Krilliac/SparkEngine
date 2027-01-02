#include "SparkAssetPipelineCore/AssetCooker.h"

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <locale>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#include <process.h>
#endif

namespace
{
    class GroupedNumbers final : public std::numpunct<char>
    {
      protected:
        char do_thousands_sep() const override { return ','; }
        std::string do_grouping() const override { return "\3"; }
    };

    std::string ReadFile(const std::filesystem::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    }

#if !defined(_WIN32)
    std::string QuoteShellArgument(const std::filesystem::path& path)
    {
        const std::string input = path.string();
        std::string output = "'";
        for (const char value : input)
        {
            if (value == '\'')
                output += "'\\''";
            else
                output.push_back(value);
        }
        output.push_back('\'');
        return output;
    }
#endif

    int RunCookChild(const std::filesystem::path& executable, const std::filesystem::path& source,
                     const std::filesystem::path& output, const std::filesystem::path& manifest)
    {
#if defined(_WIN32)
        const intptr_t result = ::_wspawnl(_P_WAIT, executable.c_str(), executable.c_str(), L"--cook-child",
                                           source.c_str(), output.c_str(), manifest.c_str(), nullptr);
        return result < 0 ? -1 : static_cast<int>(result);
#else
        const std::string command = QuoteShellArgument(executable) + " --cook-child " + QuoteShellArgument(source) +
                                    " " + QuoteShellArgument(output) + " " + QuoteShellArgument(manifest);
        return std::system(command.c_str());
#endif
    }

    bool HasStagedSibling(const std::filesystem::path& output)
    {
        const std::string prefix = output.filename().string() + ".spark-stage-";
        std::error_code ec;
        for (std::filesystem::directory_iterator iterator(output.parent_path(), ec), end; !ec && iterator != end;
             iterator.increment(ec))
        {
            if (iterator->path().filename().string().starts_with(prefix))
                return true;
        }
        return false;
    }
} // namespace

int main(int argc, char** argv)
{
    if (argc == 5 && std::string_view(argv[1]) == "--cook-child")
    {
        bool delayed = false;
        Spark::AssetPipeline::CookRequest request{argv[2], argv[3], argv[4], false};
        request.onProgress = [&](const auto&, std::size_t, std::size_t)
        {
            if (!delayed)
            {
                delayed = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
            }
        };
        return Spark::AssetPipeline::CookAssets(request).Succeeded() ? 0 : 2;
    }

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() / ("spark-cooker-test-" + std::to_string(nonce));
    const auto source = root / "source";
    const auto output = root / "output";
    std::filesystem::create_directories(source / "nested");
    std::ofstream(source / "nested" / "asset.txt", std::ios::binary) << "deterministic asset";
    std::ofstream(source / "zeta.bin", std::ios::binary) << "z";
    std::ofstream(source / "alpha.bin", std::ios::binary) << "a";

    const auto manifest = output / "metadata" / "manifest.json";
    Spark::AssetPipeline::CookRequest request{source, output, manifest, false};
    const auto first = Spark::AssetPipeline::CookAssets(request);
    const auto second = Spark::AssetPipeline::CookAssets(request);
    std::filesystem::remove(source / "zeta.bin");
    const auto afterStaleRemoval = Spark::AssetPipeline::CookAssets(request);
    const std::string manifestAfterStaleRemoval = ReadFile(manifest);
    const auto overlapping = Spark::AssetPipeline::CookAssets({source, source / "output", {}, true});
    const auto escapedManifest = Spark::AssetPipeline::CookAssets({source, output, root / "outside.json", false});

    bool aliasedOutputPassed = true;
#if !defined(_WIN32)
    // Host aliases above the temporary directory are allowed. A symlink below it must be
    // rejected before canonicalization, whether the caller supplies the manifest or not.
    namespace fs = std::filesystem;
    const auto canonicalRoot = fs::canonical(root);
    const auto aliasedRoot = root / "aliased-root";
    std::error_code aliasError;
    fs::create_directory_symlink(canonicalRoot, aliasedRoot, aliasError);
    if (aliasError)
    {
        std::cerr << "Could not create output alias fixture: " << aliasError.message() << '\n';
        aliasedOutputPassed = false;
    }
    else
    {
        const auto checkOutput = [&](const fs::path& name, const fs::path& relativeManifest)
        {
            const auto cook = [&](const fs::path& directory)
            {
                const auto path = relativeManifest.empty() ? fs::path{} : directory / relativeManifest;
                return Spark::AssetPipeline::CookAssets({source, directory, path, false});
            };
            const auto direct = canonicalRoot / name;
            const auto rejected = cook(aliasedRoot / name);
            auto lock = direct;
            lock += ".spark-cook.lock";
            if (rejected.Succeeded() || rejected.error != "unsafe or missing source, output or manifest path" ||
                rejected.updatedCount != 0 || rejected.unchangedCount != 0 || !rejected.manifestSha256.empty() ||
                !rejected.records.empty() || fs::symlink_status(direct).type() != fs::file_type::not_found ||
                fs::symlink_status(lock).type() != fs::file_type::not_found || HasStagedSibling(direct))
            {
                std::cerr << "Expected alias rejection for " << name << ", error='" << rejected.error << "'\n";
                return false;
            }

            // The identical payload and manifest must publish through the real parent.
            const auto accepted = cook(direct);
            const auto published =
                relativeManifest.empty() ? direct / "spark-cook-manifest.json" : direct / relativeManifest;
            if (!accepted.Succeeded() || accepted.updatedCount != 2 || accepted.unchangedCount != 0 ||
                accepted.records.size() != 2 || accepted.manifestSha256 != afterStaleRemoval.manifestSha256 ||
                manifestAfterStaleRemoval.empty() || !fs::is_regular_file(published) ||
                ReadFile(published) != manifestAfterStaleRemoval ||
                !fs::is_regular_file(direct / "nested" / "asset.txt") ||
                ReadFile(direct / "nested" / "asset.txt") != "deterministic asset" ||
                !fs::is_regular_file(direct / "alpha.bin") || ReadFile(direct / "alpha.bin") != "a" ||
                HasStagedSibling(direct))
            {
                std::cerr << "Canonical output mismatch for " << name << ", error='" << accepted.error << "'\n";
                return false;
            }
            return true;
        };
        const bool explicitPassed = checkOutput("aliased-output", "metadata/manifest.json");
        const bool defaultPassed = checkOutput("aliased-default-output", {});
        aliasedOutputPassed = explicitPassed && defaultPassed;
    }
#endif

    std::error_code symlinkError;
    const auto external = root / "external";
    std::filesystem::create_directories(external);
    std::ofstream(external / "escape.bin") << "escape";
    std::filesystem::create_directory_symlink(external, source / "linked", symlinkError);
    const bool symlinkAvailable = !symlinkError;
    const auto afterSymlink = Spark::AssetPipeline::CookAssets(request);

    const auto externalManifest = external / "manifest.json";
    std::ofstream(externalManifest) << "preserve";
    const auto linkedManifest = output / "linked-manifest.json";
    std::error_code manifestLinkError;
    std::filesystem::create_symlink(externalManifest, linkedManifest, manifestLinkError);
    const bool manifestLinkAvailable = !manifestLinkError;
    Spark::AssetPipeline::CookResult throughLinkedManifest;
    if (manifestLinkAvailable)
        throughLinkedManifest = Spark::AssetPipeline::CookAssets({source, output, linkedManifest, false});
    const std::string externalManifestBytes = ReadFile(externalManifest);

    const auto internalManifest = output / "internal-manifest.json";
    std::ofstream(internalManifest) << "preserve-internal";
    const auto internalManifestLink = output / "internal-manifest-link.json";
    std::error_code internalManifestLinkError;
    std::filesystem::create_symlink(internalManifest, internalManifestLink, internalManifestLinkError);
    const bool internalManifestLinkAvailable = !internalManifestLinkError;
    Spark::AssetPipeline::CookResult throughInternalManifestLink;
    if (internalManifestLinkAvailable)
        throughInternalManifestLink = Spark::AssetPipeline::CookAssets({source, output, internalManifestLink, false});

    const auto hardLinkedManifest = output / "hard-linked-manifest.json";
    std::error_code hardLinkError;
    std::filesystem::create_hard_link(internalManifest, hardLinkedManifest, hardLinkError);
    const bool hardLinkAvailable = !hardLinkError;
    Spark::AssetPipeline::CookResult throughHardLinkedManifest;
    if (hardLinkAvailable)
        throughHardLinkedManifest = Spark::AssetPipeline::CookAssets({source, output, hardLinkedManifest, false});
    const std::string internalManifestBytes = ReadFile(internalManifest);

    const auto directSource = root / "direct-source.bin";
    const auto directOutput = root / "direct-output.bin";
    std::ofstream(directSource, std::ios::binary) << "new bytes";
    std::ofstream(directOutput, std::ios::binary) << "old bytes";
    bool directUpdated = false;
    std::string directError;
    const bool wrongDigestAccepted = Spark::AssetPipeline::CookFile(directSource, directOutput, std::string(64, '0'),
                                                                    false, directUpdated, directError);
    const std::string directBytes = ReadFile(directOutput);

    // CookFile accepts ordinary relative paths, just as the CLI's --output does.
    const auto previousWorkingDirectory = std::filesystem::current_path();
    std::filesystem::current_path(root);
    bool relativeUpdated = false;
    std::string relativeError;
    const bool relativeFirst = Spark::AssetPipeline::CookFile("direct-source.bin", "relative-output.bin", {}, false,
                                                              relativeUpdated, relativeError);
    const bool relativeFirstUpdated = relativeUpdated;
    const bool relativeSecond = Spark::AssetPipeline::CookFile("direct-source.bin", "relative-output.bin", {}, false,
                                                               relativeUpdated, relativeError);
    std::filesystem::current_path(previousWorkingDirectory);
    const bool relativeCookPassed = relativeFirst && relativeFirstUpdated && relativeSecond && !relativeUpdated &&
                                    ReadFile(root / "relative-output.bin") == "new bytes";
    bool snapshotUpdated = false;
    std::string snapshotError;
    const bool snapshotAccepted =
        Spark::AssetPipeline::CookFileInRoot(root, directSource, root / "snapshot.bin", snapshotUpdated, snapshotError);
    const bool snapshotEscaped = Spark::AssetPipeline::CookFileInRoot(
        source, directSource, root / "escaped-snapshot.bin", snapshotUpdated, snapshotError);
    const bool snapshotCookPassed = snapshotAccepted && !snapshotEscaped &&
                                    ReadFile(root / "snapshot.bin") == "new bytes" &&
                                    !std::filesystem::exists(root / "escaped-snapshot.bin");

    // Stream integer formatting must be independent of the process's global locale.
    const auto localeSource = root / "locale-source";
    const auto localeOutput = root / "locale-output";
    std::filesystem::create_directories(localeSource);
    std::ofstream(localeSource / "large.bin", std::ios::binary) << std::string(1234, 'x');
    std::ofstream(localeSource / "empty.bin", std::ios::binary);
    const auto classicCook = Spark::AssetPipeline::CookAssets({localeSource, localeOutput, {}, false});
    const std::string classicManifest = ReadFile(localeOutput / "spark-cook-manifest.json");
    const auto previousLocale = std::locale::global(std::locale(std::locale::classic(), new GroupedNumbers));
    const auto groupedCook = Spark::AssetPipeline::CookAssets({localeSource, localeOutput, {}, false});
    std::locale::global(previousLocale);
    const bool localeCookPassed =
        classicCook.Succeeded() && groupedCook.Succeeded() &&
        classicCook.manifestSha256 == groupedCook.manifestSha256 &&
        classicManifest == ReadFile(localeOutput / "spark-cook-manifest.json") &&
        classicManifest.find("\"size\": 1234") != std::string::npos && classicCook.records.size() == 2 &&
        classicCook.records.front().path == "empty.bin" && classicCook.records.front().size == 0 &&
        classicCook.records.front().sha256 == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

    const auto collisionSource = root / "collision-source";
    const auto collisionOutput = root / "collision-output";
    std::filesystem::create_directories(collisionSource / "nested");
    std::ofstream(collisionSource / "asset.bin") << "asset";
    std::ofstream(collisionSource / "nested" / "asset.bin") << "nested asset";
    bool manifestConflictsRejected = true;
    for (const bool dryRun : {false, true})
    {
        for (const auto& candidate : {collisionOutput, collisionOutput / "asset.bin",
                                      collisionOutput / "asset.bin" / "manifest.json", collisionOutput / "nested"})
        {
            const auto conflict =
                Spark::AssetPipeline::CookAssets({collisionSource, collisionOutput, candidate, dryRun});
            manifestConflictsRejected = manifestConflictsRejected && !conflict.Succeeded() &&
                                        !std::filesystem::exists(collisionOutput) && !HasStagedSibling(collisionOutput);
        }
    }

    const auto unicodeSource = root / "unicode-source";
    const auto unicodeOutput = root / "unicode-output";
    const auto unicodeNested = std::filesystem::path(u8"\u00E9");
    const auto unicodeFile = unicodeNested / std::filesystem::path(u8"\u96EA.bin");
    std::filesystem::create_directories(unicodeSource / unicodeNested);
    std::ofstream(unicodeSource / unicodeFile, std::ios::binary) << "portable unicode";
    std::ofstream(unicodeSource / std::filesystem::path(u8"\u03A9.txt"), std::ios::binary) << "ordered unicode";
    const auto unicodeFirst = Spark::AssetPipeline::CookAssets({unicodeSource, unicodeOutput, {}, false});
    const auto unicodeSecond = Spark::AssetPipeline::CookAssets({unicodeSource, unicodeOutput, {}, false});
    const std::string expectedUnicodePath = "\xC3\xA9/\xE9\x9B\xAA.bin";
    const bool unicodePassed = unicodeFirst.Succeeded() && unicodeSecond.Succeeded() &&
                               unicodeFirst.manifestSha256 == unicodeSecond.manifestSha256 &&
                               std::any_of(unicodeFirst.records.begin(), unicodeFirst.records.end(),
                                           [&](const auto& record) { return record.path == expectedUnicodePath; });

    bool controlFilenamePassed = true;
#if !defined(_WIN32)
    const auto controlSource = root / "control-source";
    const auto controlOutput = root / "control-output";
    std::filesystem::create_directories(controlSource);
    std::string controlName = "control-";
    for (const int value : {1, 8, 9, 10, 12, 13, 31})
        controlName.push_back(static_cast<char>(value));
    controlName += "-quote\".bin";
    std::ofstream(controlSource / controlName, std::ios::binary) << "control filename";
    const auto controlResult = Spark::AssetPipeline::CookAssets(
        {controlSource, controlOutput, controlOutput / "metadata" / "manifest.json", false});
    const std::string controlManifest = ReadFile(controlOutput / "metadata" / "manifest.json");
    controlFilenamePassed =
        controlResult.Succeeded() &&
        controlManifest.find("control-\\u0001\\b\\t\\n\\f\\r\\u001f-quote\\\".bin") != std::string::npos &&
        controlManifest.find(static_cast<char>(1)) == std::string::npos &&
        controlManifest.find(static_cast<char>(8)) == std::string::npos &&
        controlManifest.find(static_cast<char>(12)) == std::string::npos &&
        controlManifest.find(static_cast<char>(13)) == std::string::npos &&
        controlManifest.find(static_cast<char>(31)) == std::string::npos;

    const auto ambiguousSource = root / "ambiguous-source";
    std::filesystem::create_directories(ambiguousSource);
    std::ofstream(ambiguousSource / "nested\\asset.bin") << "ambiguous separator";
    const auto ambiguous = Spark::AssetPipeline::CookAssets({ambiguousSource, root / "ambiguous-output", {}, false});
    controlFilenamePassed = controlFilenamePassed && !ambiguous.Succeeded() &&
                            ambiguous.error.find("backslash") != std::string::npos &&
                            !std::filesystem::exists(root / "ambiguous-output");
#endif

    // SEC-120 asset-cooker-input: the walk checks each source entry by path, and the copy used
    // to open that name again, so whatever replaced the entry in between was cooked. The swaps
    // happen in onProgress, after the walk and before the next file is copied.
    bool swapRefused = true;
    bool parentSwapRefused = true;
    bool nonUtf8Refused = true;
    bool nonUtf8FixtureUnavailable = false;
    std::string swapError;
    std::string parentSwapError;
    std::string nonUtf8Error;
#if !defined(_WIN32)
    const auto secret = root / "secret.txt";
    std::ofstream(secret, std::ios::binary) << "SECRET OUTSIDE THE SOURCE TREE";

    const auto swapSource = root / "swap-source";
    const auto swapOutput = root / "swap-output";
    std::filesystem::create_directories(swapSource);
    std::ofstream(swapSource / "a.txt", std::ios::binary) << "first";
    std::ofstream(swapSource / "b.txt", std::ios::binary) << "second";
    Spark::AssetPipeline::CookRequest swapRequest{swapSource, swapOutput, {}, false};
    swapRequest.onProgress = [&](const Spark::AssetPipeline::CookRecord& record, std::size_t, std::size_t)
    {
        if (record.path == "a.txt")
        {
            std::error_code swapEc;
            std::filesystem::remove(swapSource / "b.txt", swapEc);
            std::filesystem::create_symlink(secret, swapSource / "b.txt", swapEc);
        }
    };
    const auto swapped = Spark::AssetPipeline::CookAssets(swapRequest);
    swapError = swapped.error;
    swapRefused = !swapped.Succeeded() && ReadFile(swapOutput / "b.txt").empty();

    const auto parentSource = root / "parent-swap-source";
    const auto parentOutput = root / "parent-swap-output";
    const auto outsideDirectory = root / "outside-directory";
    std::filesystem::create_directories(parentSource / "sub");
    std::filesystem::create_directories(outsideDirectory);
    std::ofstream(parentSource / "a.txt", std::ios::binary) << "first";
    std::ofstream(parentSource / "sub" / "c.txt", std::ios::binary) << "inside";
    std::ofstream(outsideDirectory / "c.txt", std::ios::binary) << "SECRET OUTSIDE THE SOURCE TREE";
    Spark::AssetPipeline::CookRequest parentRequest{parentSource, parentOutput, {}, false};
    parentRequest.onProgress = [&](const Spark::AssetPipeline::CookRecord& record, std::size_t, std::size_t)
    {
        if (record.path == "a.txt")
        {
            std::error_code swapEc;
            std::filesystem::remove_all(parentSource / "sub", swapEc);
            std::filesystem::create_directory_symlink(outsideDirectory, parentSource / "sub", swapEc);
        }
    };
    const auto parentSwapped = Spark::AssetPipeline::CookAssets(parentRequest);
    parentSwapError = parentSwapped.error;
    parentSwapRefused = !parentSwapped.Succeeded() && ReadFile(parentOutput / "sub" / "c.txt").empty();

    // A POSIX name is bytes; one that is not UTF-8 was written raw into the JSON manifest.
    const auto badNameSource = root / "bad-name-source";
    const auto badNameOutput = root / "bad-name-output";
    std::filesystem::create_directories(badNameSource);
    const auto controlPath = badNameSource / "valid-name.bin";
    bool controlWritten = false;
    {
        std::ofstream control(controlPath, std::ios::binary);
        control << "bytes";
        control.flush();
        controlWritten = control.good();
    }
    controlWritten = controlWritten && ReadFile(controlPath) == "bytes" && std::filesystem::remove(controlPath);
    const std::string invalidName = "bad-\xFF\xFE.bin";
    errno = 0;
    std::ofstream invalidFile(badNameSource / invalidName, std::ios::binary);
    const int creationError = errno;
    nonUtf8Error = "fixture creation errno=" + std::to_string(creationError) + ": " +
                   std::generic_category().message(creationError);
    nonUtf8Refused = false;
    if (invalidFile.is_open())
    {
        invalidFile << "bytes";
        invalidFile.flush();
        const bool written = invalidFile.good();
        invalidFile.close();
        const auto entry = std::filesystem::directory_iterator(badNameSource);
        if (controlWritten && written && entry != std::filesystem::directory_iterator{} &&
            entry->path().filename().native() == invalidName)
        {
            const auto badName = Spark::AssetPipeline::CookAssets({badNameSource, badNameOutput, {}, false});
            nonUtf8Error = badName.error;
            nonUtf8Refused = !badName.Succeeded() && badName.error.find("UTF-8") != std::string::npos &&
                             !std::filesystem::exists(badNameOutput);
        }
    }
#if defined(__APPLE__)
    else if (controlWritten && (creationError == EILSEQ || creationError == EINVAL) &&
             std::filesystem::is_empty(badNameSource))
    {
        // APFS can refuse invalid UTF-8 before the cooker can read the entry.
        // Report that limitation rather than claiming the cooker rejected it.
        nonUtf8FixtureUnavailable = true;
        std::cout << "Asset cooker invalid-UTF-8 filesystem case not exercised: filename creation refused\n";
    }
#else
    (void)creationError;
#endif
#endif

    const auto concurrentSourceA = root / "concurrent-source-a";
    const auto concurrentSourceB = root / "concurrent-source-b";
    const auto concurrentOutput = root / "concurrent-output";
    std::filesystem::create_directories(concurrentSourceA / "pair");
    std::filesystem::create_directories(concurrentSourceB / "pair");
    std::ofstream(concurrentSourceA / "pair" / "first.txt") << "generation-a";
    std::ofstream(concurrentSourceA / "pair" / "second.txt") << "generation-a";
    std::ofstream(concurrentSourceB / "pair" / "first.txt") << "generation-b";
    std::ofstream(concurrentSourceB / "pair" / "second.txt") << "generation-b";
    const auto concurrentManifest = concurrentOutput / "metadata" / "manifest.json";
    const auto executable = std::filesystem::absolute(argv[0]);
    auto childA =
        std::async(std::launch::async,
                   [&] { return RunCookChild(executable, concurrentSourceA, concurrentOutput, concurrentManifest); });
    auto childB =
        std::async(std::launch::async,
                   [&] { return RunCookChild(executable, concurrentSourceB, concurrentOutput, concurrentManifest); });
    const int childAResult = childA.get();
    const int childBResult = childB.get();
    const std::string concurrentFirst = ReadFile(concurrentOutput / "pair" / "first.txt");
    const std::string concurrentSecond = ReadFile(concurrentOutput / "pair" / "second.txt");
    const bool concurrentPassed = childAResult == 0 && childBResult == 0 && !concurrentFirst.empty() &&
                                  concurrentFirst == concurrentSecond && std::filesystem::exists(concurrentManifest);

    // Containment is decided on NORMALIZED paths. lexically_relative does not
    // normalize, so <root>/a/../../escaped.json used to relativize to
    // "a/../../escaped.json", whose FIRST component is "a" - an escape that a
    // check inspecting only the front accepts. IsContained lives in an anonymous
    // namespace, so it is exercised here through the public manifest target.
    // These two cases cook into their OWN output root: a successful cook publishes
    // by renaming a fresh generation over the output root, so sharing `output`
    // here would delete the artifacts the assertions below still describe.
    const auto traversalOutput = root / "traversal-output";
    const auto unnormalizedEscape = traversalOutput / "a" / ".." / ".." / "escaped.json";
    const auto escapeResult = Spark::AssetPipeline::CookAssets({source, traversalOutput, unnormalizedEscape, false});
    const bool escapeRejected = !escapeResult.Succeeded() && !std::filesystem::exists(root / "escaped.json");

    // The mirror case: a path that only *looks* like traversal but normalizes back
    // inside the root must still be accepted, or the fix would be a denial of
    // service dressed up as a security check.
    const auto normalizedInside = traversalOutput / "a" / ".." / "inside-manifest.json";
    const auto insideResult = Spark::AssetPipeline::CookAssets({source, traversalOutput, normalizedInside, false});
    const bool insideAccepted =
        insideResult.Succeeded() && std::filesystem::is_regular_file(traversalOutput / "inside-manifest.json");

    // The two CookAssets cases above cannot distinguish the normalization fix: the
    // cooker runs std::filesystem::absolute(...).lexically_normal() on the manifest
    // candidate BEFORE containment is decided, so the un-normalized form never
    // reaches the predicate and the pre-fix code rejected it just the same. Drive the
    // predicate directly with inputs that are NOT already lexically normal, so these
    // assertions can actually fail if the normalization is removed.
    const std::filesystem::path containmentRoot = std::filesystem::path("C:/Build/Out").make_preferred();
    const bool unnormalizedEscapeCaught =
        !Spark::AssetPipeline::IsPathContained(containmentRoot / "a" / ".." / ".." / "escaped.json", containmentRoot);
    const bool unnormalizedInsideAccepted =
        Spark::AssetPipeline::IsPathContained(containmentRoot / "a" / ".." / "inside.json", containmentRoot);
    const bool plainChildAccepted =
        Spark::AssetPipeline::IsPathContained(containmentRoot / "nested" / "asset.bin", containmentRoot);
    const bool siblingRejected = !Spark::AssetPipeline::IsPathContained(
        std::filesystem::path("C:/Build/Outside/x.bin").make_preferred(), containmentRoot);
#if defined(_WIN32)
    // NTFS is case-insensitive while std::filesystem::path equality is not, so a
    // differently-cased spelling of the same output root (a different CLI flag, a
    // config file, a normalised-drive shell) used to relativize to an escaping
    // "../../build/out/..." form and reject a legitimate target.
    const bool caseInsensitiveAccepted = Spark::AssetPipeline::IsPathContained(
        std::filesystem::path("C:/build/out/manifest.json").make_preferred(), containmentRoot);
#else
    const bool caseInsensitiveAccepted = true;
#endif
    const bool containmentPassed = unnormalizedEscapeCaught && unnormalizedInsideAccepted && plainChildAccepted &&
                                   siblingRejected && caseInsensitiveAccepted;
    const bool containedRelativePassed =
        Spark::AssetPipeline::RelativePathWithin(root / "Assets" / "nested" / "file.bin", root / "Assets") ==
            std::filesystem::path("nested/file.bin") &&
        Spark::AssetPipeline::RelativePathWithin(root / "Outside" / "file.bin", root / "Assets").empty() &&
        Spark::AssetPipeline::RelativePathWithin(root / "Assets", root / "Assets") == ".";
#if defined(_WIN32)
    auto upperRoot = (root / "Assets").native();
    std::transform(upperRoot.begin(), upperRoot.end(), upperRoot.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towupper(ch)); });
    const bool caseRelativePassed = Spark::AssetPipeline::RelativePathWithin(root / "Assets" / "nested" / "File.bin",
                                                                             std::filesystem::path(upperRoot)) ==
                                    std::filesystem::path("nested/File.bin");
#else
    const bool caseRelativePassed = true;
#endif

    const auto asset = std::find_if(first.records.begin(), first.records.end(),
                                    [](const auto& record) { return record.path == "nested/asset.txt"; });
    const bool passed =
        first.Succeeded() && second.Succeeded() && afterStaleRemoval.Succeeded() && afterSymlink.Succeeded() &&
        first.updatedCount == 3 && second.unchangedCount == 3 && afterStaleRemoval.updatedCount == 0 &&
        afterStaleRemoval.unchangedCount == 2 && !std::filesystem::exists(output / "zeta.bin") &&
        manifestAfterStaleRemoval.find("zeta.bin") == std::string::npos && std::filesystem::exists(manifest) &&
        !HasStagedSibling(output) && !HasStagedSibling(concurrentOutput) &&
        first.manifestSha256 == second.manifestSha256 && first.records.size() == 3 &&
        first.records[0].path == "alpha.bin" && first.records[1].path == "nested/asset.txt" &&
        first.records[2].path == "zeta.bin" && asset != first.records.end() &&
        asset->sha256 == "fd6c741e8f5199df6b0f7bff1652d6c8731105d5239533876d929d41b581bc2b" &&
        !overlapping.Succeeded() && !escapedManifest.Succeeded() && !std::filesystem::exists(root / "outside.json") &&
        (!symlinkAvailable || !std::filesystem::exists(output / "linked" / "escape.bin")) &&
        (!manifestLinkAvailable || (!throughLinkedManifest.Succeeded() && externalManifestBytes == "preserve")) &&
        (!internalManifestLinkAvailable ||
         (!throughInternalManifestLink.Succeeded() && internalManifestBytes == "preserve-internal")) &&
        (!hardLinkAvailable ||
         (!throughHardLinkedManifest.Succeeded() && internalManifestBytes == "preserve-internal")) &&
        !wrongDigestAccepted && directBytes == "old bytes" && relativeCookPassed && snapshotCookPassed &&
        containedRelativePassed && caseRelativePassed && localeCookPassed && manifestConflictsRejected &&
        unicodePassed && controlFilenamePassed && aliasedOutputPassed && concurrentPassed && escapeRejected &&
        insideAccepted && containmentPassed && swapRefused && parentSwapRefused &&
        (nonUtf8Refused || nonUtf8FixtureUnavailable) &&
        std::filesystem::is_regular_file(output / "nested" / "asset.txt");
    if (!passed)
    {
        std::cerr << "Asset cooker deterministic/incremental contract failed\n"
                  << "swapRefused=" << swapRefused << " error='" << swapError
                  << "' parentSwapRefused=" << parentSwapRefused << " error='" << parentSwapError
                  << "' nonUtf8Refused=" << nonUtf8Refused << " fixtureUnavailable=" << nonUtf8FixtureUnavailable
                  << " error='" << nonUtf8Error << "'\n"
                  << "first=" << first.Succeeded() << " error='" << first.error << "' updated=" << first.updatedCount
                  << " unchanged=" << first.unchangedCount << "\n"
                  << "second=" << second.Succeeded() << " error='" << second.error
                  << "' updated=" << second.updatedCount << " unchanged=" << second.unchangedCount << "\n"
                  << "stale=" << afterStaleRemoval.Succeeded() << " error='" << afterStaleRemoval.error
                  << "' updated=" << afterStaleRemoval.updatedCount << " unchanged=" << afterStaleRemoval.unchangedCount
                  << "\n"
                  << "symlink=" << afterSymlink.Succeeded() << " error='" << afterSymlink.error << "'\n"
                  << "overlapRejected=" << !overlapping.Succeeded()
                  << " escapedRejected=" << !escapedManifest.Succeeded()
                  << " linkedRejected=" << (!manifestLinkAvailable || !throughLinkedManifest.Succeeded())
                  << " internalLinkedRejected="
                  << (!internalManifestLinkAvailable || !throughInternalManifestLink.Succeeded())
                  << " hardLinkedRejected=" << (!hardLinkAvailable || !throughHardLinkedManifest.Succeeded()) << "\n"
                  << "unnormalizedEscapeRejected=" << escapeRejected << " normalizedInsideAccepted=" << insideAccepted
                  << " insideError='" << insideResult.error << "'\n"
                  << "containment: unnormalizedEscapeCaught=" << unnormalizedEscapeCaught
                  << " unnormalizedInsideAccepted=" << unnormalizedInsideAccepted
                  << " plainChildAccepted=" << plainChildAccepted << " siblingRejected=" << siblingRejected
                  << " caseInsensitiveAccepted=" << caseInsensitiveAccepted << "\n"
                  << "unicode=" << unicodePassed << " control=" << controlFilenamePassed
                  << " relativeCook=" << relativeCookPassed << " localeCook=" << localeCookPassed
                  << " snapshotCook=" << snapshotCookPassed
                  << " manifestConflictsRejected=" << manifestConflictsRejected
                  << " aliasedOutput=" << aliasedOutputPassed << " children=" << childAResult << ',' << childBResult
                  << " concurrentFirst='" << concurrentFirst << "' concurrentSecond='" << concurrentSecond
                  << "' manifest=" << std::filesystem::exists(concurrentManifest) << "\n"
                  << "preserved fixture: " << root << "\n";
        return 1;
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return 0;
}
