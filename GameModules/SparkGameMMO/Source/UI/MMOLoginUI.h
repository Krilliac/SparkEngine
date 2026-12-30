/**
 * @file MMOLoginUI.h
 * @brief ImGui-based login, character select, and character creation screens
 * @author Spark Engine Team
 * @date 2026
 *
 * Manages the client-side UI flow before entering the game world:
 * 1. Login/Register screen (username + password)
 * 2. Character Select screen (list existing characters, enter world or delete)
 * 3. Character Creation screen (name, race, class, appearance)
 *
 * The UI state machine drives which panel is visible. Once a character is
 * selected and "Enter World" is pressed, the module transitions to gameplay.
 */

#pragma once

#include "Account/MMOAccountSystem.h"
#include "Character/MMOCharacterSystem.h"
#include <Spark/IEngineContext.h>
#include <Spark/SecureMemory.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MMO
{

    class MMOCharacterSystem;
    class MMOSessionGate;

    /// @brief UI flow state machine
    enum class LoginUIState : uint8_t
    {
        Login,           ///< Login/register form
        CharacterSelect, ///< Character list
        CharacterCreate, ///< Character creation form
        EnteringWorld,   ///< Transition to gameplay
        InGame           ///< UI hidden, game is running
    };

    /// @brief Callback when a character enters the world
    using EnterWorldCallback = std::function<void(uint32_t accountId, uint32_t characterId)>;

    /// @brief Client-side authentication route invoked instead of local MMOAccountSystem when connected as a client
    using ClientAuthCallback = std::function<AuthResult(bool isRegister, std::string_view username,
                                                        std::string_view password, std::string_view email)>;

    /**
     * @brief Login, character select, and character creation UI panels
     */
    class MMOLoginUI
    {
      public:
        MMOLoginUI() = default;
        ~MMOLoginUI() = default;

        bool Initialize(Spark::IEngineContext* context, MMOAccountSystem* accountSys, MMOCharacterSystem* charSys);
        void Update(float deltaTime);
        void Shutdown();
        void RenderUI();
        /// True if this frame belongs to a login screen, even if a button just entered the world.
        [[nodiscard]] bool RenderPreWorldFrame();

        void SetEnterWorldCallback(EnterWorldCallback cb) { m_enterWorldCallback = std::move(cb); }

        /// @brief Bind network role source and remote authentication callback for NetworkRole::Client sessions.
        void BindClientAuth(Spark::Net::NetworkManager* netMgr, ClientAuthCallback authCallback = {});

        /// @brief Bind network role source and an MMOSessionGate transport for NetworkRole::Client sessions.
        void BindClientAuth(Spark::Net::NetworkManager* netMgr, MMOSessionGate* sessionGate);

        /// @brief Submit a login attempt (routes via client auth on NetworkRole::Client, local MMOAccountSystem otherwise).
        AuthResult SubmitLogin(std::string_view username, std::string_view password);

        /// @brief Submit a registration attempt (routes via client auth on NetworkRole::Client, local MMOAccountSystem otherwise).
        AuthResult SubmitRegister(std::string_view username, std::string_view password, std::string_view email = {});

        /// @brief Submit character creation (routes via MMOSessionGate on NetworkRole::Client, local MMOCharacterSystem otherwise).
        CharacterCreateResult SubmitCreateCharacter(const CharacterCreateRequest& req);

        /// @brief Submit enter-world selection (routes via MMOSessionGate on NetworkRole::Client, local systems otherwise).
        bool SubmitEnterWorld(uint32_t characterId, std::string_view characterName = {});

        /// @brief Submit character deletion (fails closed on NetworkRole::Client; local MMOCharacterSystem otherwise).
        bool SubmitDeleteCharacter(uint32_t characterId);

        /// @brief Character roster visible to the selection UI (server-acknowledged roster on NetworkRole::Client).
        std::vector<CharacterSummary> GetVisibleCharacters() const;

        bool HasPendingGateRequest() const { return m_pendingGateOperation != 0; }
        const std::string& GetCreateError() const { return m_createError; }

        const std::string& GetLoginError() const { return m_loginError; }
        const std::string& GetLoginSuccess() const { return m_loginSuccess; }
        uint32_t GetLoggedInAccountId() const { return m_loggedInAccountId; }
        const std::string& GetSessionToken() const { return m_sessionToken; }

        LoginUIState GetState() const { return m_state; }
        void SetState(LoginUIState state)
        {
            m_loginPassword.Clear();
            m_state = state;
            m_enterWorldTimer = state == LoginUIState::EnteringWorld ? ENTER_WORLD_DELAY : 0.0f;
        }
        void ReturnToCharacterSelect();
        void ReturnToLogin();

      private:
        void RenderLoginScreen();
        void RenderCharacterSelectScreen();
        void RenderCharacterCreateScreen();
        void RenderEnteringWorldScreen();
        Spark::Net::NetworkManager* ResolveNetworkManager() const;
        bool IsClientNetworkRole() const;

        Spark::IEngineContext* m_context{nullptr};
        MMOAccountSystem* m_accountSys{nullptr};
        MMOCharacterSystem* m_charSys{nullptr};
        Spark::Net::NetworkManager* m_netMgr{nullptr};
        MMOSessionGate* m_sessionGate{nullptr};
        ClientAuthCallback m_clientAuthCallback;
        EnterWorldCallback m_enterWorldCallback;
        uint8_t m_pendingGateOperation{0};
        uint32_t m_pendingGateRequestId{0};
        CharacterSummary m_pendingRemoteCharacter{};
        std::vector<CharacterSummary> m_remoteCharacters;

        LoginUIState m_state{LoginUIState::Login};

        // Login form state
        char m_loginUsername[64]{};
        Spark::SensitiveCharBuffer<64> m_loginPassword;
        bool m_isRegistering{false};
        char m_registerEmail[128]{};
        std::string m_loginError;
        std::string m_loginSuccess;

        // Session data
        std::string m_sessionToken;
        uint32_t m_loggedInAccountId{0};

        // Character select state
        int m_selectedCharIndex{-1};
        bool m_confirmDelete{false};
        float m_enterWorldTimer{0.0f};

        // Character creation state
        char m_createName[32]{};
        int m_selectedRace{0};
        int m_selectedClass{0};
        int m_faceIndex{0};
        int m_hairIndex{0};
        int m_hairColorIndex{0};
        int m_skinColorIndex{0};
        int m_bodyTypeIndex{0};
        int m_markingIndex{0};
        std::string m_createError;

        static constexpr float ENTER_WORLD_DELAY = 2.0f;
    };

} // namespace MMO
