/**
 * @file TestWave7PublicSdkMmofpsNetData.cpp
 * @brief TERRAFRONT SDK v17 account, wire, persistence and area handoff regressions.
 */
#include "TestFramework.h"
#include "Account/TFAccountSystem.h"
#include "Account/TFCrypto.h"
#include "Net/TFHandoffParticipant.h"
#include "Net/TFScramWire.h"
#include "Persistence/TFJsonStrict.h"

#include <Spark/JsonUtils.h>
#include <Spark/Version.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

using namespace Terrafront;

namespace
{
    namespace fs = std::filesystem;

    std::string DigestHex(const Crypto::Sha256Digest& digest)
    {
        return Crypto::ToHex(digest.data(), digest.size());
    }

    const std::vector<uint8_t> kSalt = Crypto::FromHex("000102030405060708090a0b0c0d0e0f");

    struct TestStore
    {
        fs::path directory = fs::temp_directory_path() / ("tf-sdk17-" + TFAccountSystem::GenerateSalt());
        bool created = fs::create_directory(directory);
        TFDatabase db;

        ~TestStore()
        {
            db.Close();
            std::error_code ec;
            if (created)
                fs::remove_all(directory, ec);
        }

        bool Open() { return created && db.Open(directory / "accounts.db"); }
    };
} // namespace

TEST(Wave7PublicSdkMmofpsNetData_Sha256Empty)
{
    EXPECT_EQ(DigestHex(Crypto::Sha256(nullptr, 0)),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

TEST(Wave7PublicSdkMmofpsNetData_Sha256Fips)
{
    EXPECT_EQ(DigestHex(Crypto::Sha256("abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(Wave7PublicSdkMmofpsNetData_HmacRfc4231Case2)
{
    EXPECT_EQ(DigestHex(Crypto::HmacSha256("Jefe", "what do ya want for nothing?")),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

TEST(Wave7PublicSdkMmofpsNetData_HmacRfc4231LongKey)
{
    EXPECT_EQ(DigestHex(Crypto::HmacSha256(std::string(131, '\xaa'),
                                           "Test Using Larger Than Block-Size Key - Hash Key First")),
              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

TEST(Wave7PublicSdkMmofpsNetData_Pbkdf2PartialSecondBlock)
{
    const std::vector<uint8_t> salt{'s', 'a', 'l', 't'};
    EXPECT_EQ(Crypto::ToHex(Crypto::Pbkdf2HmacSha256("password", salt, 2, 40)),
              "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43830651afcb5c862f");
    EXPECT_TRUE(Crypto::Pbkdf2HmacSha256("password", salt, 2, 0).empty());
}

TEST(Wave7PublicSdkMmofpsNetData_Pbkdf2BinaryPassword)
{
    EXPECT_EQ(Crypto::ToHex(Crypto::Pbkdf2HmacSha256(std::string("p\0ss", 4),
                                                     Crypto::FromHex("00112233445566778899aabbccddeeff"), 17, 48)),
              "1e869d1a4e89544a817576324bb9e5923f2d8e38542d46e63d93fdca5ab72208161bd3d8f1154a026e43856217f29ef5");
}

TEST(Wave7PublicSdkMmofpsNetData_HexAndBase64)
{
    EXPECT_EQ(Crypto::ToHex(Crypto::FromHex("00ABff")), "00abff");
    EXPECT_TRUE(Crypto::FromHex("abc").empty());
    EXPECT_TRUE(Crypto::FromHex("00x1").empty());
    EXPECT_EQ(Crypto::Base64Encode({0xff}), "/w==");
    EXPECT_EQ(Crypto::Base64Encode({0xff, 0x00}), "/wA=");
    EXPECT_EQ(Crypto::Base64Encode({0xff, 0x00, 0x01}), "/wAB");
}

// Independently computed with Python hashlib.pbkdf2_hmac and hmac.digest.
TEST(Wave7PublicSdkMmofpsNetData_ScramKeysAndProof)
{
    const auto keys = Crypto::DeriveScramKeys("pencil", kSalt, 4096);
    EXPECT_EQ(DigestHex(keys.clientKey), "056d77126a04e65d7efa55127b19a92631a6947dfff7b597e9a2f2e5f1d19cb9");
    EXPECT_EQ(DigestHex(keys.storedKey), "cc709da25db4e38fd9c96ccf2e2ee8c40a4291a98ac3d67e13853f400a5dff96");
    EXPECT_EQ(DigestHex(keys.serverKey), "75de697813a2b559cb345bbb566c0ff8788369ac383940afdfde9e5425a16221");
    const auto message = TFAccountSystem::ScramAuthMessage("user", "client", "server", kSalt, 4096);
    EXPECT_EQ(DigestHex(Crypto::ScramClientProof(keys, message)),
              "3c982c7488c0d37ac38feb08e1bc443e56e0ea2dae04a388a3dc58a9960784b3");
}

TEST(Wave7PublicSdkMmofpsNetData_ScramEscapedIdentity)
{
    EXPECT_EQ(TFAccountSystem::ScramAuthMessage("a=b,c", "cl", "sv", kSalt, 150000),
              "n=a=3Db=2Cc,r=cl,r=clsv,s=AAECAwQFBgcICQoLDA0ODw==,i=150000,c=biws,r=clsv");
}

TEST(Wave7PublicSdkMmofpsNetData_RegistrationRequiresRandomSalt)
{
    TestStore store;
    ASSERT_TRUE(store.Open());
    TFAccountSystem accounts;
    accounts.SetDatabase(&store.db);
    accounts.SetRandomSource([](void*, size_t) noexcept { return false; });
    EXPECT_TRUE(accounts.Register("pilot", "test-password").err == TFAuthErr::ServerError);
    TFAccountRecord row;
    EXPECT_FALSE(store.db.FindAccountByUsername("pilot", row));
    accounts.SetRandomSource(nullptr);
    EXPECT_TRUE(accounts.Register("pilot", "test-password").ok);
}

TEST(Wave7PublicSdkMmofpsNetData_SessionOwnership)
{
    TFAccountSystem accounts;
    EXPECT_FALSE(accounts.BindSession(11, 0));
    ASSERT_TRUE(accounts.BindSession(11, 7));
    ASSERT_TRUE(accounts.BindSession(12, 8));
    EXPECT_FALSE(accounts.BindSession(12, 7));
    EXPECT_EQ(accounts.AccountForClient(12), uint64_t{8});
    accounts.ClearSession(11);
    EXPECT_TRUE(accounts.BindSession(12, 7));
    EXPECT_TRUE(accounts.BindSession(13, 8));
}

TEST(Wave7PublicSdkMmofpsNetData_WireLoginVerifiesBothPeers)
{
    TestStore store;
    ASSERT_TRUE(store.Open());
    TFAccountSystem accounts;
    accounts.SetDatabase(&store.db);
    TFAuthErr error{};
    const auto registration = MakeScramRegistration("pilot", "test-password", error);
    ASSERT_TRUE(registration.has_value());
    const auto registered = RegisterFromRequest(accounts, *registration);
    ASSERT_TRUE(registered.ok);
    TFScramClient client;
    const auto start = client.Start("pilot", "test-password");
    TF_LoginChallenge challenge{};
    ASSERT_TRUE(MakeLoginChallenge(accounts.BeginLogin(18, TFWireUsername(start.user)), challenge));
    const auto proof = client.Answer(challenge, error);
    ASSERT_TRUE(proof.has_value());
    const auto result = CompleteLoginFromProof(accounts, 18, *proof);
    ASSERT_TRUE(result.auth.ok);
    EXPECT_EQ(result.auth.accountId, registered.accountId);
    TF_AuthReply reply{};
    reply.ok = 1;
    std::copy(result.serverSignature.begin(), result.serverSignature.end(), reply.serverSignature);
    EXPECT_TRUE(client.VerifyServer(reply));
    EXPECT_FALSE(CompleteLoginFromProof(accounts, 18, *proof).auth.ok);
}

TEST(Wave7PublicSdkMmofpsNetData_CredentialMessageMetadata)
{
    EXPECT_TRUE(GetTFMessageSecurityMetadata(TFMsg::LoginProof).sensitive);
    EXPECT_TRUE(GetTFMessageSecurityMetadata(TFMsg::RegisterRequest).sensitive);
    EXPECT_FALSE(GetTFMessageSecurityMetadata(TFMsg::ClientInput).sensitive);
    EXPECT_FALSE(GetTFMessageSecurityMetadata(TFMsg::LoginProof).localOnly);
}

TEST(Wave7PublicSdkMmofpsNetData_JsonDuplicateDecodedKeys)
{
    std::string detail;
    EXPECT_FALSE(JsonStrict::ValidateLexemes(R"({"id":1,"\u0069d":2})", {}, detail));
    EXPECT_FALSE(detail.empty());
    EXPECT_TRUE(JsonStrict::ValidateLexemes(R"([{"id":1},{"id":2}])", {}, detail));
}

TEST(Wave7PublicSdkMmofpsNetData_JsonIntegerPolicy)
{
    std::string detail;
    EXPECT_FALSE(JsonStrict::ValidateLexemes(R"({"id":1e2})", {}, detail));
    EXPECT_FALSE(JsonStrict::ValidateLexemes(R"({"xp":-1})", {}, detail));
    EXPECT_TRUE(JsonStrict::ValidateLexemes(R"({"seconds":1.25,"id":2})", {"seconds"}, detail));
    EXPECT_FALSE(JsonStrict::ValidateLexemes(R"({"seconds":1.25,"id":2.5})", {"seconds"}, detail));
}

TEST(Wave7PublicSdkMmofpsNetData_JsonStrictRoundTrip)
{
    Spark::Json::Value value, copy;
    constexpr std::string_view document = R"({"name":"a\"b","rank":4})";
    ASSERT_TRUE(Spark::Json::ParseStrict(document, &value));
    ASSERT_TRUE(Spark::Json::ParseStrict(Spark::Json::Stringify(value), &copy));
    EXPECT_EQ(copy["name"].AsString(), "a\"b");
    EXPECT_EQ(copy["rank"].AsInt(), 4);
    EXPECT_FALSE(Spark::Json::ParseStrict("{} trailing", &copy));
}

TEST(Wave7PublicSdkMmofpsNetData_JsonBudget)
{
    Spark::Json::JsonLimits limits;
    limits.maxBytes = 3;
    Spark::Json::Value value;
    EXPECT_TRUE(Spark::Json::ParseBounded("[1]", limits, &value));
    EXPECT_FALSE(Spark::Json::ParseBounded("[12]", limits, &value));
}

#ifdef ENABLE_NETWORKING
namespace
{
    struct PawnAuthority final : TFHandoffParticipant::IAuthority
    {
        int captures = 0;
        bool suspended = false;
        bool ResolveContinent(Spark::Net::AreaID area, std::string& key) const override
        {
            key = area == 1 ? "alpha" : "beta";
            return area == 1 || area == 2;
        }
        bool Capture(uint64_t, TFHandoffState& state) override
        {
            ++captures;
            state.player = 17;
            state.health = 85;
            return true;
        }
        bool CanInstall(uint64_t, const TFHandoffState& state) const override { return state.IsValid(); }
        bool Suspend(uint64_t) override
        {
            suspended = true;
            return true;
        }
        bool Install(const TFCharacterRecord&, const TFHandoffState& state) override
        {
            suspended = false;
            return state.player == 17 && state.health == 85;
        }
        void Retire(uint64_t) override {}
    };
} // namespace

TEST(Wave7PublicSdkMmofpsNetData_HandoffRejectsInvalidIdentity)
{
    TestStore store;
    ASSERT_TRUE(store.Open());
    ASSERT_TRUE(store.db.BindAuthority("alpha"));
    PawnAuthority authority;
    TFHandoffParticipant participant(store.db, authority);
    Spark::Net::HandoffRequest request{"tf/01", 1, 1, 2};
    EXPECT_TRUE(participant.Prepare(request) == Spark::Net::HandoffResult::Rejected);
    request.sessionId = TFHandoffParticipant::SessionId(1);
    request.epoch = 0;
    EXPECT_TRUE(participant.Prepare(request) == Spark::Net::HandoffResult::Rejected);
    EXPECT_EQ(authority.captures, 0);
}

TEST(Wave7PublicSdkMmofpsNetData_HandoffRollbackRestoresPawn)
{
    using Spark::Net::HandoffResult;
    TestStore store;
    ASSERT_TRUE(store.Open());
    TFAccountRecord account;
    TFCharacterRecord row;
    ASSERT_TRUE(store.db.CreateAccount("pilot", "salt", "hash", account));
    ASSERT_TRUE(store.db.CreateCharacter(account.id, "Pilot", FactionId::MRA, row));
    ASSERT_TRUE(store.db.BindAuthority("alpha"));
    ASSERT_TRUE(store.db.ClaimCharacter(row.id, row));
    PawnAuthority authority;
    TFHandoffParticipant participant(store.db, authority);
    const Spark::Net::HandoffRequest request{TFHandoffParticipant::SessionId(row.id), 1, 1, 2};
    ASSERT_TRUE(participant.Prepare(request) == HandoffResult::Applied);
    EXPECT_TRUE(authority.suspended);
    EXPECT_TRUE(participant.Prepare(request) == HandoffResult::Duplicate);
    EXPECT_EQ(authority.captures, 1);
    EXPECT_TRUE(participant.Transfer(request) == HandoffResult::Applied);
    EXPECT_TRUE(participant.Abort(request) == HandoffResult::Applied);
    EXPECT_FALSE(authority.suspended);
    ASSERT_TRUE(store.db.FindCharacter(row.id, row));
    EXPECT_TRUE(row.migrationOperation.empty());
    EXPECT_EQ(row.residentContinent, "alpha");
}
#endif

TEST(Wave7PublicSdkMmofpsNetData_PublicAndLocalIncludesOnly)
{
    static_assert(SPARK_SDK_VERSION >= 17);
    const auto source = fs::path(SPARK_TEST_SOURCE_DIR) / "GameModules/SparkGameMMOFPS/Source";
    for (const auto* folder : {"Account", "Console", "Core", "Data", "Net", "Persistence", "Utils"})
    {
        size_t scanned = 0;
        for (const auto& file : fs::recursive_directory_iterator(source / folder))
        {
            if (!file.is_regular_file())
                continue;
            std::ifstream input(file.path());
            ASSERT_TRUE(input.good());
            ++scanned;
            for (std::string line; std::getline(input, line);)
            {
                const auto hash = line.find_first_not_of(" \t");
                if (hash == std::string::npos || line[hash] != '#')
                    continue;
                const auto directive = line.find_first_not_of(" \t", hash + 1);
                if (directive == std::string::npos || line.compare(directive, 7, "include") != 0)
                    continue;
                const auto start = line.find_first_of("\"<", directive + 7);
                ASSERT_NE(start, std::string::npos);
                const auto end = line.find_first_of("\">", start + 1);
                ASSERT_NE(end, std::string::npos);
                const auto name = line.substr(start + 1, end - start - 1);
                const fs::path header(name);
                ASSERT_FALSE(header.has_root_path() || std::ranges::find(header, "..") != header.end());
                if (name.starts_with("Spark/") || fs::is_regular_file(source / header) ||
                    fs::is_regular_file(file.path().parent_path() / header))
                    continue;
                // Public ImGui is optional. Persistence uses the native OS file-lock APIs.
                EXPECT_TRUE(line[start] == '<' &&
                            (name.find_first_of("./\\") == std::string::npos || name == "imgui.h" ||
                             name == "windows.h" || name == "unistd.h" || name == "fcntl.h" || name == "sys/file.h"));
            }
            EXPECT_TRUE(input.eof());
        }
        EXPECT_GT(scanned, size_t{0});
    }
}
