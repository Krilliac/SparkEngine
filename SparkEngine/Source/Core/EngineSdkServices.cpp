/**
 * @file EngineSdkServices.cpp
 * @brief Resolve public module services from this context's current registry.
 */
#include "EngineContext.h"
#include "Audio/MusicManager.h"
#include "Engine/Cinematic/Sequencer.h"
#include "Engine/Destruction/DestructionSystem.h"
#include "Engine/Dialogue/DialogueSystem.h"
#include "Engine/Replay/ReplaySystem.h"
#include "Engine/SaveSystem/SaveSystem.h"

Spark::ISaveService* EngineContext::GetSaveService()
{
    return GetSaveSystem();
}

Spark::Audio::IMusicService* EngineContext::GetMusicService()
{
    return GetMusic();
}

Spark::IDialogueService* EngineContext::GetDialogueService()
{
    return GetDialogue();
}

Spark::IDestructionService* EngineContext::GetDestructionService()
{
    return GetDestruction();
}

Spark::IReplayService* EngineContext::GetReplayService()
{
    return GetReplay();
}

Spark::Cinematic::ISequenceService* EngineContext::GetSequenceService()
{
    return GetCinematic();
}
