/**
 * @file MMOLoginUI.cpp
 * @brief Login, character select, and character creation ImGui panels
 */

#include "MMOLoginUI.h"
#include "Account/MMOAccountSystem.h"
#include "Character/MMOCharacterSystem.h"
#include "Session/MMOSessionGate.h"
#include <Spark/ModuleLog.h>
#include <Spark/NativeDiagnostics.h>
#include <Spark/NativeNetwork.h>

#ifdef SPARK_HAS_IMGUI
#include <Spark/UiTheme.h>
#include <imgui.h>
#endif

#include <algorithm>
#include <cstring>

namespace MMO
{
#ifdef SPARK_HAS_IMGUI
    namespace
    {
        using Spark::Ui::Sdk::Color;
        using Spark::Ui::Sdk::kFallbackError;
        using Spark::Ui::Sdk::kFallbackSuccess;
        using Spark::Ui::Sdk::kFallbackTextOnAccent;
        using Spark::Ui::Sdk::kFallbackWarning;
        using Spark::Ui::Sdk::Runtime;
        using Spark::Ui::Sdk::UiRole;

        float LoginPx(float logical)
        {
            if (const auto* block = Runtime(); block && block->scale > 0.0f)
            {
                return logical * block->scale;
            }
            const auto& style = ImGui::GetStyle();
            return logical * std::max(0.5f, style.FontScaleMain * style.FontScaleDpi);
        }

        void PrepareLoginWindow(float width)
        {
            const auto* viewport = ImGui::GetMainViewport();
            const float margin = LoginPx(16.0f);
            const ImVec2 limit(std::max(1.0f, viewport->WorkSize.x - margin * 2.0f),
                               std::max(1.0f, viewport->WorkSize.y - margin * 2.0f));
            const float constrained = std::min(limit.x, LoginPx(width));
            ImGui::SetNextWindowSizeConstraints(ImVec2(constrained, 0.0f), ImVec2(constrained, limit.y));
            ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        }

        // Flow the next control onto its own row when it no longer fits, including at high DPI.
        void ContinueLoginRow(const char* label)
        {
            const auto& style = ImGui::GetStyle();
            const float required = ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f + style.ItemSpacing.x;
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            if (ImGui::GetItemRectMax().x + required <= right)
            {
                ImGui::SameLine();
            }
        }

        void LoginFieldWidth(const char* caption)
        {
            const float label = ImGui::CalcTextSize(caption).x + ImGui::GetStyle().ItemInnerSpacing.x;
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - label));
        }

        ImVec4 LoginText(UiRole role, ImU32 fallback)
        {
            return ImGui::ColorConvertU32ToFloat4(Color(role, fallback));
        }
    } // namespace
#endif

    bool MMOLoginUI::Initialize(Spark::IEngineContext* context, MMOAccountSystem* accountSys,
                                MMOCharacterSystem* charSys)
    {
        if (!accountSys || !charSys)
        {
            return false;
        }
        if (m_accountSys || m_charSys || m_context)
        {
            Shutdown();
        }

        m_context = context;
        m_accountSys = accountSys;
        m_charSys = charSys;
        m_netMgr = context ? context->GetNetwork() : nullptr;
        m_state = LoginUIState::Login;
        m_loginError.clear();
        m_loginSuccess.clear();
        m_pendingGateOperation = 0;
        m_pendingGateRequestId = 0;
        m_pendingRemoteCharacter = {};
        m_remoteCharacters.clear();
        std::memset(m_loginUsername, 0, sizeof(m_loginUsername));
        m_loginPassword.Clear();
        std::memset(m_registerEmail, 0, sizeof(m_registerEmail));
        std::memset(m_createName, 0, sizeof(m_createName));
        Spark::ModuleLog::Info(m_context, "MMO Login UI initialized");
        Spark::NativeDiagnostics::ConsoleLogInfo(m_context, "[MMO] Login UI initialized");
        return true;
    }

    void MMOLoginUI::Update(float deltaTime)
    {
#ifdef ENABLE_NETWORKING
        if (m_pendingGateOperation != 0 && m_sessionGate && IsClientNetworkRole())
        {
            const auto& reply = m_sessionGate->GetLastReply();
            const auto expectedOp = static_cast<SessionGateWire::Operation>(m_pendingGateOperation);
            if (reply.response && reply.operation == expectedOp && m_pendingGateRequestId != 0 &&
                reply.requestId == m_pendingGateRequestId)
            {
                m_pendingGateOperation = 0;
                m_pendingGateRequestId = 0;
                if (reply.status == SessionGateWire::Status::Ok)
                {
                    if (expectedOp == SessionGateWire::Operation::Login)
                    {
                        m_loggedInAccountId = reply.accountId;
                        m_sessionToken.clear();
                        m_remoteCharacters.clear();
                        m_loginError.clear();
                        m_loginSuccess.clear();
                        m_state = LoginUIState::CharacterSelect;
                        m_selectedCharIndex = -1;
                    }
                    else if (expectedOp == SessionGateWire::Operation::Register)
                    {
                        m_loginSuccess = "Account created! You can now log in.";
                        m_loginError.clear();
                        m_isRegistering = false;
                    }
                    else if (expectedOp == SessionGateWire::Operation::CreateCharacter)
                    {
                        CharacterSummary created = m_pendingRemoteCharacter;
                        created.characterId = reply.characterId;
                        created.areaId = reply.areaId != 0 ? reply.areaId : 1u;
                        created.areaName = "Area " + std::to_string(created.areaId);
                        if (created.characterId != 0)
                        {
                            m_remoteCharacters.erase(
                                std::remove_if(m_remoteCharacters.begin(), m_remoteCharacters.end(),
                                               [&](const CharacterSummary& existing)
                                               { return existing.characterId == created.characterId; }),
                                m_remoteCharacters.end());
                            m_remoteCharacters.push_back(std::move(created));
                        }
                        m_pendingRemoteCharacter = {};
                        m_createError.clear();
                        ReturnToCharacterSelect();
                    }
                    else if (expectedOp == SessionGateWire::Operation::EnterWorld)
                    {
                        SetState(LoginUIState::EnteringWorld);
                        if (m_enterWorldCallback)
                        {
                            m_enterWorldCallback(m_loggedInAccountId, reply.characterId);
                        }
                    }
                }
                else
                {
                    if (expectedOp == SessionGateWire::Operation::CreateCharacter)
                    {
                        m_pendingRemoteCharacter = {};
                        m_createError = "Server rejected character creation.";
                    }
                    else
                    {
                        m_loginError = "Server rejected request.";
                        m_loginSuccess.clear();
                    }
                }
            }
        }
#endif

        if (m_state != LoginUIState::EnteringWorld)
        {
            return;
        }

        m_enterWorldTimer -= std::max(deltaTime, 0.0f);
        if (m_enterWorldTimer <= 0.0f)
        {
            m_enterWorldTimer = 0.0f;
            m_state = LoginUIState::InGame;
        }
    }

    void MMOLoginUI::Shutdown()
    {
        m_loginPassword.Clear();
        m_enterWorldCallback = {};
        m_clientAuthCallback = {};
        m_sessionGate = nullptr;
        m_netMgr = nullptr;
        m_pendingGateOperation = 0;
        m_pendingGateRequestId = 0;
        m_pendingRemoteCharacter = {};
        m_remoteCharacters.clear();
        m_sessionToken.clear();
        m_loggedInAccountId = 0;
        m_selectedCharIndex = -1;
        m_confirmDelete = false;
        m_enterWorldTimer = 0.0f;
        m_state = LoginUIState::Login;
        m_loginError.clear();
        m_loginSuccess.clear();
        m_accountSys = nullptr;
        m_charSys = nullptr;
        m_context = nullptr;
    }

    Spark::Net::NetworkManager* MMOLoginUI::ResolveNetworkManager() const
    {
        if (m_netMgr)
        {
            return m_netMgr;
        }
        return m_context ? m_context->GetNetwork() : nullptr;
    }

    bool MMOLoginUI::IsClientNetworkRole() const
    {
        const auto* netMgr = ResolveNetworkManager();
        return netMgr && Spark::Net::NativeNetwork::InstanceGetRole(*netMgr) == Spark::Net::NativeNetworkRole::Client;
    }

    void MMOLoginUI::BindClientAuth(Spark::Net::NetworkManager* netMgr, ClientAuthCallback authCallback)
    {
        m_netMgr = netMgr;
        m_sessionGate = nullptr;
        m_clientAuthCallback = std::move(authCallback);
        m_pendingGateOperation = 0;
        m_pendingGateRequestId = 0;
    }

    void MMOLoginUI::BindClientAuth(Spark::Net::NetworkManager* netMgr, MMOSessionGate* sessionGate)
    {
        m_netMgr = netMgr;
        m_sessionGate = sessionGate;
        m_clientAuthCallback = {};
        m_pendingGateOperation = 0;
        m_pendingGateRequestId = 0;
    }

    AuthResult MMOLoginUI::SubmitLogin(std::string_view username, std::string_view password)
    {
        AuthResult result{};
        if (IsClientNetworkRole())
        {
            if (m_pendingGateOperation != 0)
            {
                result.success = false;
                result.errorMessage = "Another server request is already pending.";
                m_loginError = result.errorMessage;
                m_loginSuccess.clear();
                return result;
            }
            if (m_clientAuthCallback)
            {
                result = m_clientAuthCallback(false, username, password, {});
            }
#ifdef ENABLE_NETWORKING
            else if (m_sessionGate)
            {
                SessionGateWire::Packet packet{};
                packet.operation = SessionGateWire::Operation::Login;
                if (username.empty() || username.size() >= packet.username.size() || password.empty() ||
                    password.size() >= packet.password.size())
                {
                    result.success = false;
                    result.errorMessage = "Invalid credential length for client session gate.";
                    m_loginError = result.errorMessage;
                    m_loginSuccess.clear();
                    return result;
                }
                std::memcpy(packet.username.data(), username.data(), username.size());
                std::memcpy(packet.password.data(), password.data(), password.size());
                uint32_t sentRequestId = 0;
                const bool sent = m_sessionGate->Send(packet, &sentRequestId);
                Spark::SecureErase(packet.password.data(), packet.password.size());
                if (!sent || sentRequestId == 0)
                {
                    result.success = false;
                    result.errorMessage = "Client login failed: session gate rejected outbound packet.";
                    m_loginError = result.errorMessage;
                    m_loginSuccess.clear();
                    return result;
                }
                m_pendingGateRequestId = sentRequestId;
                m_pendingGateOperation = static_cast<uint8_t>(SessionGateWire::Operation::Login);
                result.success = false;
                result.errorMessage = "Authenticating with server...";
                m_loginError.clear();
                m_loginSuccess = result.errorMessage;
                return result;
            }
#endif
            else
            {
                result.success = false;
                result.errorMessage = "Client authentication failed: remote session gate is not bound.";
                m_loginError = result.errorMessage;
                m_loginSuccess.clear();
                return result;
            }
        }
        else
        {
            if (!m_accountSys)
            {
                result.success = false;
                result.errorMessage = "Account system is not available.";
                m_loginError = result.errorMessage;
                m_loginSuccess.clear();
                return result;
            }
            result = m_accountSys->Login(std::string(username), password);
        }

        if (result.success)
        {
            Spark::ModuleLog::Info(m_context, "Login UI: login successful for {}", username);
            m_sessionToken = result.sessionToken;
            m_loggedInAccountId = result.accountId;
            m_loginError.clear();
            m_loginSuccess.clear();
            m_state = LoginUIState::CharacterSelect;
            m_selectedCharIndex = -1;
        }
        else
        {
            m_loginError = result.errorMessage.empty() ? "Login failed." : result.errorMessage;
            m_loginSuccess.clear();
        }
        return result;
    }

    AuthResult MMOLoginUI::SubmitRegister(std::string_view username, std::string_view password, std::string_view email)
    {
        AuthResult result{};
        if (IsClientNetworkRole())
        {
            if (m_pendingGateOperation != 0)
            {
                result.success = false;
                result.errorMessage = "Another server request is already pending.";
                m_loginError = result.errorMessage;
                m_loginSuccess.clear();
                return result;
            }
            if (m_clientAuthCallback)
            {
                result = m_clientAuthCallback(true, username, password, email);
            }
#ifdef ENABLE_NETWORKING
            else if (m_sessionGate)
            {
                SessionGateWire::Packet packet{};
                packet.operation = SessionGateWire::Operation::Register;
                if (username.empty() || username.size() >= packet.username.size() || password.empty() ||
                    password.size() >= packet.password.size())
                {
                    result.success = false;
                    result.errorMessage = "Invalid credential length for client session gate.";
                    m_loginError = result.errorMessage;
                    m_loginSuccess.clear();
                    return result;
                }
                std::memcpy(packet.username.data(), username.data(), username.size());
                std::memcpy(packet.password.data(), password.data(), password.size());
                uint32_t sentRequestId = 0;
                const bool sent = m_sessionGate->Send(packet, &sentRequestId);
                Spark::SecureErase(packet.password.data(), packet.password.size());
                if (!sent || sentRequestId == 0)
                {
                    result.success = false;
                    result.errorMessage = "Client registration failed: session gate rejected outbound packet.";
                    m_loginError = result.errorMessage;
                    m_loginSuccess.clear();
                    return result;
                }
                m_pendingGateRequestId = sentRequestId;
                m_pendingGateOperation = static_cast<uint8_t>(SessionGateWire::Operation::Register);
                result.success = false;
                result.errorMessage = "Registering account with server...";
                m_loginError.clear();
                m_loginSuccess = result.errorMessage;
                return result;
            }
#endif
            else
            {
                result.success = false;
                result.errorMessage = "Client registration failed: remote session gate is not bound.";
                m_loginError = result.errorMessage;
                m_loginSuccess.clear();
                return result;
            }
        }
        else
        {
            if (!m_accountSys)
            {
                result.success = false;
                result.errorMessage = "Account system is not available.";
                m_loginError = result.errorMessage;
                m_loginSuccess.clear();
                return result;
            }
            result = m_accountSys->Register(std::string(username), password, std::string(email));
        }

        if (result.success)
        {
            m_loginSuccess = "Account created! You can now log in.";
            m_loginError.clear();
            m_isRegistering = false;
        }
        else
        {
            m_loginError = result.errorMessage.empty() ? "Registration failed." : result.errorMessage;
            m_loginSuccess.clear();
        }
        return result;
    }

    void MMOLoginUI::ReturnToCharacterSelect()
    {
        m_loginPassword.Clear();
        m_state = LoginUIState::CharacterSelect;
        m_selectedCharIndex = -1;
        m_confirmDelete = false;
    }

    void MMOLoginUI::ReturnToLogin()
    {
        Spark::ModuleLog::Debug(m_context, "Login UI: returning to login screen");
        if (!IsClientNetworkRole() && !m_sessionToken.empty() && m_accountSys)
        {
            m_accountSys->Logout(m_sessionToken);
        }
        m_sessionToken.clear();
        m_loginPassword.Clear();
        m_loggedInAccountId = 0;
        m_pendingGateOperation = 0;
        m_pendingGateRequestId = 0;
        m_pendingRemoteCharacter = {};
        m_remoteCharacters.clear();
        m_state = LoginUIState::Login;
        m_loginError.clear();
        m_loginSuccess.clear();
    }

    std::vector<CharacterSummary> MMOLoginUI::GetVisibleCharacters() const
    {
        if (IsClientNetworkRole())
        {
            return m_remoteCharacters;
        }
        return m_charSys ? m_charSys->GetCharacters(m_loggedInAccountId) : std::vector<CharacterSummary>{};
    }

    CharacterCreateResult MMOLoginUI::SubmitCreateCharacter(const CharacterCreateRequest& req)
    {
        CharacterCreateResult result{};
        if (IsClientNetworkRole())
        {
            if (m_pendingGateOperation != 0)
            {
                result.success = false;
                result.errorMessage = "Another server request is already pending.";
                m_createError = result.errorMessage;
                return result;
            }
#ifdef ENABLE_NETWORKING
            if (m_sessionGate)
            {
                SessionGateWire::Packet packet{};
                packet.operation = SessionGateWire::Operation::CreateCharacter;
                if (req.name.empty() || req.name.size() >= packet.name.size())
                {
                    result.success = false;
                    result.errorMessage = "Invalid character name length for client session gate.";
                    m_createError = result.errorMessage;
                    return result;
                }
                std::memcpy(packet.name.data(), req.name.data(), req.name.size());
                packet.race = static_cast<uint8_t>(req.race);
                packet.classId = static_cast<uint8_t>(req.classId);
                uint32_t sentRequestId = 0;
                if (!m_sessionGate->Send(packet, &sentRequestId) || sentRequestId == 0)
                {
                    result.success = false;
                    result.errorMessage = "Client character creation failed: session gate rejected outbound packet.";
                    m_createError = result.errorMessage;
                    return result;
                }
                m_pendingRemoteCharacter = {};
                m_pendingRemoteCharacter.name = req.name;
                m_pendingRemoteCharacter.race = req.race;
                m_pendingRemoteCharacter.classId = req.classId;
                m_pendingRemoteCharacter.level = 1;
                m_pendingRemoteCharacter.appearance = req.appearance;
                m_pendingGateRequestId = sentRequestId;
                m_pendingGateOperation = static_cast<uint8_t>(SessionGateWire::Operation::CreateCharacter);
                result.success = false;
                result.errorMessage = "Creating character on server...";
                m_createError.clear();
                return result;
            }
#endif
            result.success = false;
            result.errorMessage = "Client character creation failed: remote session gate is not bound.";
            m_createError = result.errorMessage;
            return result;
        }

        if (!m_charSys)
        {
            result.success = false;
            result.errorMessage = "Character system is not available.";
            m_createError = result.errorMessage;
            return result;
        }
        result = m_charSys->CreateCharacter(m_loggedInAccountId, req);
        if (result.success)
        {
            m_createError.clear();
            ReturnToCharacterSelect();
        }
        else
        {
            m_createError = result.errorMessage;
        }
        return result;
    }

    bool MMOLoginUI::SubmitEnterWorld(uint32_t characterId, std::string_view characterName)
    {
        if (characterId == 0)
        {
            return false;
        }
        if (IsClientNetworkRole())
        {
            if (m_pendingGateOperation != 0)
            {
                m_loginError = "Another server request is already pending.";
                return false;
            }
#ifdef ENABLE_NETWORKING
            if (m_sessionGate)
            {
                SessionGateWire::Packet packet{};
                packet.operation = SessionGateWire::Operation::EnterWorld;
                packet.characterId = characterId;
                uint32_t sentRequestId = 0;
                if (!m_sessionGate->Send(packet, &sentRequestId) || sentRequestId == 0)
                {
                    m_loginError = "Client enter-world failed: session gate rejected outbound packet.";
                    return false;
                }
                m_pendingGateRequestId = sentRequestId;
                m_pendingGateOperation = static_cast<uint8_t>(SessionGateWire::Operation::EnterWorld);
                m_loginError.clear();
                return true;
            }
#endif
            m_loginError = "Client enter-world failed: remote session gate is not bound.";
            return false;
        }

        if (m_accountSys)
        {
            m_accountSys->SetActiveCharacter(m_sessionToken, characterId);
        }
        SetState(LoginUIState::EnteringWorld);
        if (m_enterWorldCallback)
        {
            m_enterWorldCallback(m_loggedInAccountId, characterId);
        }
        if (!characterName.empty())
        {
            Spark::ModuleLog::Info(m_context, "Login UI: entering world as {}", characterName);
            Spark::NativeDiagnostics::ConsoleLogInfo(m_context,
                                                     "[MMO] Entering world as " + std::string(characterName));
        }
        return true;
    }

    bool MMOLoginUI::SubmitDeleteCharacter(uint32_t characterId)
    {
        if (characterId == 0)
        {
            return false;
        }
        if (IsClientNetworkRole())
        {
            m_loginError = "Character deletion is unavailable on client sessions without server authorization.";
            return false;
        }
        if (!m_charSys)
        {
            return false;
        }
        const bool deleted = m_charSys->DeleteCharacter(m_loggedInAccountId, characterId);
        if (deleted)
        {
            m_selectedCharIndex = -1;
            m_confirmDelete = false;
        }
        return deleted;
    }

    bool MMOLoginUI::RenderPreWorldFrame()
    {
        if (m_state == LoginUIState::InGame)
        {
            return false;
        }
        RenderUI();
        return true;
    }

    void MMOLoginUI::RenderUI()
    {
#ifdef SPARK_HAS_IMGUI
        switch (m_state)
        {
        case LoginUIState::Login:
            RenderLoginScreen();
            break;
        case LoginUIState::CharacterSelect:
            RenderCharacterSelectScreen();
            break;
        case LoginUIState::CharacterCreate:
            RenderCharacterCreateScreen();
            break;
        case LoginUIState::EnteringWorld:
            RenderEnteringWorldScreen();
            break;
        case LoginUIState::InGame:
            break;
        }
#endif
    }

    void MMOLoginUI::RenderLoginScreen()
    {
#ifdef SPARK_HAS_IMGUI
        PrepareLoginWindow(400.0f);

        ImGui::Begin("Spark MMO - Login", nullptr,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize);

        ImGui::TextColored(LoginText(UiRole::Accent, kFallbackWarning), "Welcome to Spark MMO");
        ImGui::Separator();
        ImGui::Spacing();

        if (m_isRegistering)
        {
            ImGui::Text("Create a New Account");
            ImGui::Spacing();
        }
        else
        {
            ImGui::Text("Sign In");
            ImGui::Spacing();
        }

        LoginFieldWidth("Username");
        ImGui::InputText("Username", m_loginUsername, sizeof(m_loginUsername));

        LoginFieldWidth("Password");
        ImGui::InputText("Password", m_loginPassword.data(), m_loginPassword.capacity(), ImGuiInputTextFlags_Password);

        if (m_isRegistering)
        {
            LoginFieldWidth("Email (optional)");
            ImGui::InputText("Email (optional)", m_registerEmail, sizeof(m_registerEmail));
        }

        ImGui::Spacing();

        if (!m_loginError.empty())
        {
            ImGui::TextColored(LoginText(UiRole::Error, kFallbackError), "%s", m_loginError.c_str());
        }
        if (!m_loginSuccess.empty())
        {
            ImGui::TextColored(LoginText(UiRole::Success, kFallbackSuccess), "%s", m_loginSuccess.c_str());
        }

        ImGui::Spacing();

        if (m_isRegistering)
        {
            if (ImGui::Button("Register"))
            {
                // The view is borrowed only for this synchronous call. The
                // scope guard clears the entire UI buffer on every exit path.
                const auto clearPassword = m_loginPassword.ClearOnScopeExit();
                SubmitRegister(m_loginUsername, m_loginPassword.View(), m_registerEmail);
            }
            ContinueLoginRow("Back to Login");
            if (ImGui::Button("Back to Login"))
            {
                m_loginPassword.Clear();
                m_isRegistering = false;
                m_loginError.clear();
            }
        }
        else
        {
            if (ImGui::Button("Login"))
            {
                // AccountSystem accepts a non-owning view, so submitting does
                // not manufacture a heap string containing the password.
                const auto clearPassword = m_loginPassword.ClearOnScopeExit();
                SubmitLogin(m_loginUsername, m_loginPassword.View());
            }
            ContinueLoginRow("Create Account");
            if (ImGui::Button("Create Account"))
            {
                m_loginPassword.Clear();
                m_isRegistering = true;
                m_loginError.clear();
                m_loginSuccess.clear();
            }
        }

        if (m_state == LoginUIState::Login && !m_isRegistering && m_pendingGateOperation == 0 && !IsClientNetworkRole())
        {
            ImGui::Separator();
            if (ImGui::Button("Quick Enter Demo World"))
            {
                SetState(LoginUIState::InGame);
            }
        }
        ImGui::End();
#endif
    }

    void MMOLoginUI::RenderCharacterSelectScreen()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_charSys || !m_accountSys)
        {
            return;
        }

        PrepareLoginWindow(500.0f);

        ImGui::Begin("Spark MMO - Character Select", nullptr,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize);

        ImGui::TextColored(LoginText(UiRole::Accent, kFallbackWarning), "Select Your Character");
        ImGui::Text("Account: %s", m_loginUsername);
        ImGui::Separator();
        ImGui::Spacing();

        auto characters = GetVisibleCharacters();

        if (characters.empty())
        {
            ImGui::TextColored(LoginText(UiRole::TextSecondary, ImGui::GetColorU32(ImGuiCol_TextDisabled)),
                               "No characters found. Create one to begin!");
        }
        else
        {
            for (int i = 0; i < static_cast<int>(characters.size()); ++i)
            {
                const auto& ch = characters[i];
                const auto* raceDef = m_charSys->GetRace(ch.race);
                const auto* classDef = m_charSys->GetClass(ch.classId);

                bool selected = (m_selectedCharIndex == i);
                std::string label = ch.name + " - Lv" + std::to_string(ch.level) + " " +
                                    (raceDef ? raceDef->name : "?") + " " + (classDef ? classDef->name : "?");

                if (ImGui::Selectable(label.c_str(), selected, 0, ImVec2(0.0f, ImGui::GetFrameHeight())))
                {
                    m_selectedCharIndex = i;
                    m_confirmDelete = false;
                }

                if (selected)
                {
                    ImGui::Indent();
                    ImGui::TextColored(LoginText(UiRole::Info, ImGui::GetColorU32(ImGuiCol_TextLink)), "@ %s",
                                       ch.areaName.c_str());
                    ImGui::Unindent();
                }
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Action buttons
        bool hasSelection = m_selectedCharIndex >= 0 && m_selectedCharIndex < static_cast<int>(characters.size());

        if (hasSelection)
        {
            if (ImGui::Button("Enter World"))
            {
                const auto& ch = characters[m_selectedCharIndex];
                SubmitEnterWorld(ch.characterId, ch.name);
            }
            ContinueLoginRow("Create New");
        }

        if (ImGui::Button("Create New"))
        {
            m_state = LoginUIState::CharacterCreate;
            std::memset(m_createName, 0, sizeof(m_createName));
            m_selectedRace = 0;
            m_selectedClass = 0;
            m_faceIndex = 0;
            m_hairIndex = 0;
            m_hairColorIndex = 0;
            m_skinColorIndex = 0;
            m_bodyTypeIndex = 0;
            m_markingIndex = 0;
            m_createError.clear();
        }

        if (hasSelection)
        {
            ContinueLoginRow(m_confirmDelete ? "Confirm?" : "Delete");
            if (!m_confirmDelete)
            {
                if (ImGui::Button("Delete"))
                {
                    m_confirmDelete = true;
                }
            }
            else
            {
                ImGui::PushStyleColor(ImGuiCol_Button, Color(UiRole::Error, kFallbackError));
                ImGui::PushStyleColor(ImGuiCol_Text, Color(UiRole::TextOnAccent, kFallbackTextOnAccent));
                if (ImGui::Button("Confirm?"))
                {
                    const auto& ch = characters[m_selectedCharIndex];
                    SubmitDeleteCharacter(ch.characterId);
                    m_confirmDelete = false;
                }
                ImGui::PopStyleColor(2);
                ContinueLoginRow("Cancel");
                if (ImGui::Button("Cancel"))
                {
                    m_confirmDelete = false;
                }
            }
        }

        ContinueLoginRow("Logout");
        if (ImGui::Button("Logout"))
        {
            ReturnToLogin();
        }

        ImGui::End();
#endif
    }

    void MMOLoginUI::RenderCharacterCreateScreen()
    {
#ifdef SPARK_HAS_IMGUI
        if (!m_charSys)
        {
            return;
        }

        PrepareLoginWindow(550.0f);

        ImGui::Begin("Spark MMO - Character Creation", nullptr,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize);

        ImGui::TextColored(LoginText(UiRole::Accent, kFallbackWarning), "Create Your Character");
        ImGui::Separator();
        ImGui::Spacing();

        // === Name ===
        ImGui::Text("Character Name:");
        LoginFieldWidth("");
        ImGui::InputText("##name", m_createName, sizeof(m_createName));

        ImGui::Spacing();

        // === Race Selection ===
        ImGui::Text("Race:");
        const auto& races = m_charSys->GetAllRaces();
        for (int i = 0; i < static_cast<int>(races.size()); ++i)
        {
            if (i > 0)
            {
                ContinueLoginRow(races[i].name.c_str());
            }
            bool selected = (m_selectedRace == i);
            if (selected)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, Color(UiRole::Accent, kFallbackWarning));
                ImGui::PushStyleColor(ImGuiCol_Text, Color(UiRole::TextOnAccent, kFallbackTextOnAccent));
            }
            if (ImGui::Button(races[i].name.c_str()))
            {
                m_selectedRace = i;
                // Reset class if not valid for new race
                const auto& classes = m_charSys->GetAllClasses();
                if (m_selectedClass < static_cast<int>(classes.size()))
                {
                    if (!m_charSys->IsValidCombination(races[i].id, classes[m_selectedClass].id))
                    {
                        m_selectedClass = 0;
                    }
                }
            }
            if (selected)
            {
                ImGui::PopStyleColor(2);
            }
        }

        if (m_selectedRace < static_cast<int>(races.size()))
        {
            ImGui::TextWrapped("  %s", races[m_selectedRace].description.c_str());
            ImGui::TextColored(LoginText(UiRole::TextSecondary, ImGui::GetColorU32(ImGuiCol_TextDisabled)), "  %s",
                               races[m_selectedRace].lore.c_str());
        }

        ImGui::Spacing();

        // === Class Selection ===
        ImGui::Text("Class:");
        const auto& classes = m_charSys->GetAllClasses();
        int btnCount = 0;
        for (int i = 0; i < static_cast<int>(classes.size()); ++i)
        {
            // Only show allowed classes for selected race
            if (m_selectedRace < static_cast<int>(races.size()))
            {
                if (!m_charSys->IsValidCombination(races[m_selectedRace].id, classes[i].id))
                {
                    continue;
                }
            }
            if (btnCount > 0)
            {
                ContinueLoginRow(classes[i].name.c_str());
            }
            bool selected = (m_selectedClass == i);
            if (selected)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, Color(UiRole::Accent, kFallbackWarning));
                ImGui::PushStyleColor(ImGuiCol_Text, Color(UiRole::TextOnAccent, kFallbackTextOnAccent));
            }
            if (ImGui::Button(classes[i].name.c_str()))
            {
                m_selectedClass = i;
            }
            if (selected)
            {
                ImGui::PopStyleColor(2);
            }
            btnCount++;
        }

        if (m_selectedClass < static_cast<int>(classes.size()))
        {
            ImGui::Text("  Role: %s", classes[m_selectedClass].role.c_str());
            ImGui::TextWrapped("  %s", classes[m_selectedClass].description.c_str());
        }

        ImGui::Spacing();

        // === Stat Preview ===
        if (m_selectedRace < static_cast<int>(races.size()) && m_selectedClass < static_cast<int>(classes.size()))
        {
            auto stats = m_charSys->ComputeStats(races[m_selectedRace].id, classes[m_selectedClass].id, 1);
            ImGui::Separator();
            ImGui::Text("Starting Stats (Level 1):");
            ImGui::Columns(4, "stats", false);
            ImGui::Text("HP: %.0f", stats.health);
            ImGui::NextColumn();
            ImGui::Text("MP: %.0f", stats.mana);
            ImGui::NextColumn();
            ImGui::Text("STA: %.0f", stats.stamina);
            ImGui::NextColumn();
            ImGui::Text("SPD: %.1f", stats.moveSpeed);
            ImGui::NextColumn();
            ImGui::Text("STR: %.0f", stats.strength);
            ImGui::NextColumn();
            ImGui::Text("AGI: %.0f", stats.agility);
            ImGui::NextColumn();
            ImGui::Text("INT: %.0f", stats.intellect);
            ImGui::NextColumn();
            ImGui::Text("ARM: %.0f", stats.armor);
            ImGui::Columns(1);
            ImGui::Separator();
        }

        ImGui::Spacing();

        // === Appearance ===
        if (ImGui::TreeNode("Appearance"))
        {
            ImGui::SliderInt("Face", &m_faceIndex, 0, AppearanceOptions::MAX_FACES - 1);
            ImGui::SliderInt("Hair Style", &m_hairIndex, 0, AppearanceOptions::MAX_HAIRS - 1);
            ImGui::SliderInt("Hair Color", &m_hairColorIndex, 0, AppearanceOptions::MAX_HAIR_COLORS - 1);
            ImGui::SliderInt("Skin Color", &m_skinColorIndex, 0, AppearanceOptions::MAX_SKIN_COLORS - 1);
            ImGui::SliderInt("Body Type", &m_bodyTypeIndex, 0, AppearanceOptions::MAX_BODY_TYPES - 1);
            ImGui::SliderInt("Markings", &m_markingIndex, 0, AppearanceOptions::MAX_MARKINGS - 1);
            ImGui::TreePop();
        }

        ImGui::Spacing();

        // === Error ===
        if (!m_createError.empty())
        {
            ImGui::TextColored(LoginText(UiRole::Error, kFallbackError), "%s", m_createError.c_str());
        }

        // === Buttons ===
        if (ImGui::Button("Create Character"))
        {
            CharacterCreateRequest req;
            req.name = m_createName;
            if (m_selectedRace < static_cast<int>(races.size()))
            {
                req.race = races[m_selectedRace].id;
            }
            if (m_selectedClass < static_cast<int>(classes.size()))
            {
                req.classId = classes[m_selectedClass].id;
            }
            req.appearance.faceIndex = m_faceIndex;
            req.appearance.hairIndex = m_hairIndex;
            req.appearance.hairColorIndex = m_hairColorIndex;
            req.appearance.skinColorIndex = m_skinColorIndex;
            req.appearance.bodyTypeIndex = m_bodyTypeIndex;
            req.appearance.markingIndex = m_markingIndex;

            SubmitCreateCharacter(req);
        }
        ContinueLoginRow("Back");
        if (ImGui::Button("Back"))
        {
            ReturnToCharacterSelect();
        }

        ImGui::End();
#endif
    }

    void MMOLoginUI::RenderEnteringWorldScreen()
    {
#ifdef SPARK_HAS_IMGUI
        PrepareLoginWindow(300.0f);

        ImGui::Begin("##entering", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_AlwaysAutoResize);

        ImGui::Spacing();
        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize("Entering World...").x) * 0.5f);
        ImGui::TextColored(LoginText(UiRole::Accent, kFallbackWarning), "Entering World...");
        ImGui::Spacing();

        float progress = 1.0f - (m_enterWorldTimer / 2.0f);
        ImGui::ProgressBar(progress, ImVec2(-1.0f, ImGui::GetFrameHeight()));

        ImGui::End();

#endif
    }

} // namespace MMO
