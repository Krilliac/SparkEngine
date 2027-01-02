#pragma once

#include "Spark/IEngineContext.h"
#include <Spark/NativeDiagnostics.h>

#include <cstdint>
#include <string>

namespace RPG
{
    class RPGCharacterSystem;

    /// Game-thread bridge. Borrows its context and character system; callbacks borrow this until Shutdown.
    /// Registration allocates host-owned content; policy thunks allocate only through logging/conversion.
    /// Do not copy or move an initialized bridge: the host retains its registered address until Shutdown.
    class RPGGameplayBridge final
    {
      public:
        RPGGameplayBridge() = default;
        ~RPGGameplayBridge();
        RPGGameplayBridge(const RPGGameplayBridge&) = delete;
        RPGGameplayBridge& operator=(const RPGGameplayBridge&) = delete;
        bool Initialize(Spark::IEngineContext* context, RPGCharacterSystem* characterSystem);
        void Shutdown();
        void RenderDebugUI();

        [[nodiscard]] size_t GetRegisteredQuestCount() const;
        [[nodiscard]] size_t GetRegisteredDialogueTreeCount() const { return m_registeredDialogueTrees; }

      private:
        // Quest policy strategy (engine extension point)
        [[nodiscard]] bool CanStartQuest(uint32_t entityId, const Spark::NativeQuestDefinition& questDef) const;
        void OnQuestStarted(uint32_t entityId, const Spark::NativeQuestDefinition& questDef);
        void OnObjectiveProgress(uint32_t entityId, uint32_t questId, const Spark::NativeQuestObjective& objective);
        void OnQuestCompleted(uint32_t entityId, const Spark::NativeQuestDefinition& questDef);

        // Synchronous host callbacks borrow userData; the bridge must remain at its registered address.
        static bool CanStartThunk(uint32_t entityId, const Spark::NativeQuestDefinition& questDef, void* userData);
        static void OnStartedThunk(uint32_t entityId, const Spark::NativeQuestDefinition& questDef, void* userData);
        static void OnProgressThunk(uint32_t entityId, uint32_t questId, const Spark::NativeQuestObjective& objective,
                                    void* userData);
        static void OnCompletedThunk(uint32_t entityId, const Spark::NativeQuestDefinition& questDef, void* userData);

        void RegisterRPGQuests();
        void RegisterRPGDialogueTrees();
        void RegisterDialogueHooks();

        [[nodiscard]] uint32_t GetActiveDialogueCharacter() const;
        [[nodiscard]] float LookupCharacterStat(uint32_t characterId, const std::string& statName) const;

        Spark::IEngineContext* m_context = nullptr;
        RPGCharacterSystem* m_characterSystem = nullptr;
        size_t m_registeredDialogueTrees = 0;
    };

} // namespace RPG
