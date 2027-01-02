/**
 * @file InspectorPanel.cpp
 * @brief Implementation of the Inspector panel
 * @author Spark Engine Team
 * @date 2025
 *
 * Reads/writes actual entity component data from SceneFile and routes
 * all mutations through CommandHistory for undo/redo support.
 */

#include "InspectorPanel.h"
#include "HierarchyControls.h"
#include "InspectorWorldAssetDrop.h"
#include "SelectionManager.h"
#include "../AssetPipeline/EditorAssetDrag.h"
#include "../Core/EditorIcons.h"
#include "../Core/EditorFonts.h"
#include "../Core/EditorUI.h"
#include "../CommandHistory.h"
#include "../../../SparkEngine/Source/Utils/ContainerUtils.h"
#include "../../../SparkEngine/Source/Utils/Validate.h"
#include "Engine/ECS/Components.h"
#include "Utils/LogMacros.h"
#include "SparkUI/Fonts.h"
#include "SparkUI/Runtime.h"
#include "SparkUI/Widgets.h"
#include <imgui.h>
#include <imgui_internal.h> // ImGui::GetActiveID — identifies the widget that owns an open edit gesture
#include <iostream>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <optional>
#include <utility>

namespace SparkEditor
{

    InspectorPanel::InspectorPanel() : EditorPanel("Inspector", "inspector_panel") {}

    InspectorPanel::~InspectorPanel()
    {
        m_pendingWorldEdit.Discard();
        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }
    }

    void InspectorPanel::ResetForWorldChange()
    {
        m_pendingWorldEdit.Discard();
        m_resetEntity = entt::null;
        m_worldRenderedEntity = entt::null;
        m_missingAssets.clear();
        m_assetScanProject.clear();
        m_relinkMessage.clear();
        m_showWorldAddComponentMenu = false;
        m_showAddComponentMenu = false;
        m_inspectedObjectID = INVALID_OBJECT_ID;
        m_inspectedObject.clear();
    }

    bool InspectorPanel::Initialize()
    {
        SPARK_TRACE_ENTER(Spark::LogCategory::Editor);
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Initializing Inspector panel");

        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }

        // Drive the inspected object from the editor-wide SelectionManager
        // singleton. The Inspector follows the *primary* selection (the
        // last-clicked entity). When the selection clears, the inspector
        // shows its idle hint instead of stale component data.
        m_selectionMgrCallbackId = SelectionManager::GetInstance().OnSelectionChanged(
            [this](const SelectionChangedEvent& event)
            {
                if (event.current.empty())
                {
                    m_inspectedObjectID = INVALID_OBJECT_ID;
                    m_inspectedObject.clear();
                    return;
                }
                // Use the *back* of the order vector to match
                // SelectionManager::GetPrimarySelection() — the most
                // recently added entity is what should be inspected.
                SetInspectedObjectByID(static_cast<ObjectID>(event.current.back()));
            });

        m_isInitialized = true;
        return true;
    }

    void InspectorPanel::Update(float /*deltaTime*/)
    {
        // Nothing frame-rate dependent to update
    }

    void InspectorPanel::Render()
    {
        // EDT-210: which entity the World-backed path renders this frame. A
        // pending field edit is settled against it after the panel is drawn,
        // including frames where the panel is hidden or collapsed.
        const auto previousEntity = m_worldRenderedEntity;
        m_worldRenderedEntity = entt::null;
        if (!IsVisible())
        {
            SettlePendingWorldEdit();
            return;
        }

        if (BeginPanel())
        {
            // Unit C3: World-backed ECS inspector branch — takes priority
            // over the legacy SceneFile path below whenever EditorUI has a
            // live World and a valid selected entity (published by
            // HierarchyPanel, Unit C2).
            ::World* ecsWorld = m_editorUI ? m_editorUI->GetWorld() : nullptr;
            if (ecsWorld)
            {
                RenderMissingWorldAssets(*ecsWorld);
            }
            ::EntityID ecsSelected = m_editorUI ? m_editorUI->GetSelectedEntity() : entt::null;
            if (ecsWorld && ecsSelected != entt::null && ecsWorld->GetRegistry().valid(ecsSelected))
            {
                // Never let a focused field, a popup or its text buffer edit a different entity.
                if (previousEntity != ecsSelected)
                {
                    m_showWorldAddComponentMenu = false;
                }
                RenderWorldBackedInspector(ecsWorld, ecsSelected);
            }
            else if (ecsWorld || (m_inspectedObjectID == INVALID_OBJECT_ID && m_inspectedObject.empty()))
            {
                Spark::Ui::EmptyState(ICON_FA_MOUSE_POINTER, "Select an object to inspect",
                                      "Pick an entity in the Hierarchy or the Scene view to edit its components.");
            }
            else
            {
                RenderObjectProperties();
                ImGui::Spacing();
                RenderComponentList();

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                // Full-width "Add Component" button
                float btnWidth = ImGui::GetContentRegionAvail().x;
                if (ImGui::Button(ICON_FA_PLUS " Add Component", ImVec2(btnWidth, Spark::Ui::Px(30.0f))))
                {
                    m_showAddComponentMenu = true;
                }

                if (m_showAddComponentMenu)
                {
                    RenderAddComponentMenu();
                }
            }
        }
        EndPanel();
        SettlePendingWorldEdit();
    }

    InspectorPendingWorldEdit::CommitFn InspectorPanel::WorldEditCommitter()
    {
        return [this](const std::string& before, const std::string& description)
        { return m_editorUI && m_editorUI->RecordAppliedDocumentMutation(before, description); };
    }

    void InspectorPanel::SettlePendingWorldEdit()
    {
        const void* document = m_editorUI ? static_cast<const void*>(m_editorUI->GetWorld()) : nullptr;
        const uint64_t sequence = Spark::Editor::CommandHistory::GetInstance().GetEditSequence();
        const ImGuiContext* context = ImGui::GetCurrentContext();
        const uint32_t activeItem = context ? static_cast<uint32_t>(ImGui::GetActiveID()) : 0u;
        if (m_pendingWorldEdit.Settle(document, m_worldRenderedEntity, activeItem, sequence, WorldEditCommitter()) ==
            InspectorPendingWorldEdit::Outcome::Discarded)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor,
                           "Inspector: dropped a stale field-edit baseline (document replaced or history moved)");
        }
    }

    void InspectorPanel::FlushPendingWorldEdit()
    {
        const void* document = m_editorUI ? static_cast<const void*>(m_editorUI->GetWorld()) : nullptr;
        m_pendingWorldEdit.Flush(document, Spark::Editor::CommandHistory::GetInstance().GetEditSequence(),
                                 WorldEditCommitter());
    }

    void InspectorPanel::Shutdown()
    {
        // EditorUI already captured the final recovery snapshot (which holds
        // the applied field value) and is about to clear the history, so an
        // unfinished gesture is dropped rather than recorded mid-teardown.
        ResetForWorldChange();
        if (m_selectionMgrCallbackId != 0)
        {
            SelectionManager::GetInstance().RemoveCallback(m_selectionMgrCallbackId);
            m_selectionMgrCallbackId = 0;
        }
        EditorPanel::Shutdown();
        std::cout << "Shutting down Inspector panel\n";
    }

    bool InspectorPanel::HandleEvent(const std::string& eventType, void* eventData)
    {
        if (eventType == "ObjectSelected" && eventData)
        {
            SetInspectedObject(*static_cast<std::string*>(eventData));
            return true;
        }
        if (eventType == "ObjectSelectedByID" && eventData)
        {
            SetInspectedObjectByID(*static_cast<ObjectID*>(eventData));
            return true;
        }
        return false;
    }

    void InspectorPanel::SetScene(SceneFile* scene)
    {
        m_scene = scene;
    }

    void InspectorPanel::SetInspectedObjectByID(ObjectID objectID)
    {
        m_inspectedObjectID = objectID;
        if (m_scene)
        {
            SceneObject* obj = m_scene->FindObject(objectID);
            if (obj)
            {
                SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Inspecting object '%s' (ID=%llu)", obj->name.c_str(),
                                (unsigned long long)objectID);
                m_inspectedObject = obj->name;
            }
            else
            {
                SPARK_LOG_WARN(Spark::LogCategory::Editor, "Inspected object ID=%llu not found in scene",
                               (unsigned long long)objectID);
                m_inspectedObject.clear();
            }
        }
    }

    void InspectorPanel::SetInspectedObject(const std::string& objectId)
    {
        m_inspectedObject = objectId;
        // Try to find by name if we have a scene
        if (m_scene && !objectId.empty())
        {
            auto found = m_scene->FindObjectsByName(objectId);
            if (!found.empty())
            {
                m_inspectedObjectID = found[0]->id;
            }
        }
    }

    // ============================================================================
    // Helpers
    // ============================================================================

    bool InspectorPanel::HasComponent(ComponentType type) const
    {
        if (!m_scene || m_inspectedObjectID == INVALID_OBJECT_ID)
        {
            return false;
        }

        SceneObject* obj = m_scene->FindObject(m_inspectedObjectID);
        if (!obj)
        {
            return false;
        }

        return Spark::ContainerUtils::Contains(obj->componentTypes, type);
    }

    void InspectorPanel::AddComponent(ComponentType type)
    {
        if (!m_scene || m_inspectedObjectID == INVALID_OBJECT_ID)
        {
            return;
        }

        SceneObject* obj = m_scene->FindObject(m_inspectedObjectID);
        if (!obj)
        {
            return;
        }

        // Check if already has this component
        if (HasComponent(type))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Editor, "Object '%s' already has component type %d", obj->name.c_str(),
                           static_cast<int>(type));
            return;
        }
        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Adding component type %d to object '%s' (ID=%llu)",
                       static_cast<int>(type), obj->name.c_str(), (unsigned long long)m_inspectedObjectID);

        const ObjectID capturedID = m_inspectedObjectID;
        SceneFile* capturedScene = m_scene;
        auto& history = Spark::Editor::CommandHistory::GetInstance();

        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
            [capturedScene, capturedID, type]()
            {
                SceneObject* o = capturedScene->FindObject(capturedID);
                if (o)
                {
                    o->componentTypes.push_back(type);

                    // Also create a Component entry with default data
                    Component comp;
                    comp.type = type;
                    comp.objectID = capturedID;
                    comp.enabled = true;

                    switch (type)
                    {
                    case ComponentType::MESH_RENDERER:
                    {
                        MeshRenderer mr;
                        comp.SetData(mr);
                        break;
                    }
                    case ComponentType::LIGHT:
                    {
                        SparkEditor::Light light;
                        comp.SetData(light);
                        break;
                    }
                    case ComponentType::CAMERA:
                    {
                        SparkEditor::Camera cam;
                        comp.SetData(cam);
                        break;
                    }
                    case ComponentType::RIGID_BODY:
                    {
                        RigidBody rb;
                        comp.SetData(rb);
                        break;
                    }
                    case ComponentType::COLLIDER:
                    {
                        SparkEditor::Collider col;
                        comp.SetData(col);
                        break;
                    }
                    case ComponentType::AUDIO_SOURCE:
                    {
                        AudioSource as;
                        comp.SetData(as);
                        break;
                    }
                    case ComponentType::SPRITE_RENDERER:
                        comp.SetData(SpriteRendererData{});
                        break;
                    case ComponentType::CAMERA_2D:
                        comp.SetData(Camera2DData{});
                        break;
                    case ComponentType::RIGID_BODY_2D:
                        comp.SetData(RigidBody2DData{});
                        break;
                    case ComponentType::COLLIDER_2D:
                        comp.SetData(Collider2DData{});
                        break;
                    case ComponentType::TILEMAP:
                        comp.SetData(TilemapData{});
                        break;
                    case ComponentType::NINE_SLICE:
                        comp.SetData(NineSliceData{});
                        break;
                    case ComponentType::PIXEL_PERFECT:
                        comp.SetData(PixelPerfectData{});
                        break;
                    case ComponentType::TERRAIN:
                        comp.SetData(TerrainSceneData{});
                        break;
                    case ComponentType::PARTICLE_SYSTEM:
                        comp.SetData(ParticleEmitterData{});
                        break;
                    case ComponentType::ANIMATION:
                        comp.SetData(AnimationControllerData{});
                        break;
                    case ComponentType::SCRIPT:
                        comp.SetData(ScriptData{});
                        break;
                    case ComponentType::HEALTH:
                        comp.SetData(HealthData{});
                        break;
                    case ComponentType::AI_AGENT:
                        comp.SetData(AIAgentData{});
                        break;
                    case ComponentType::SPLINE:
                        comp.SetData(SplineData{});
                        break;
                    case ComponentType::SPLINE_FOLLOWER:
                        comp.SetData(SplineFollowerData{});
                        break;
                    case ComponentType::DECAL:
                        comp.SetData(DecalData{});
                        break;
                    case ComponentType::PROJECTILE:
                        comp.SetData(ProjectileData{});
                        break;
                    case ComponentType::INTERACTION:
                        comp.SetData(InteractionData{});
                        break;
                    case ComponentType::WEATHER:
                        comp.SetData(WeatherData{});
                        break;
                    case ComponentType::NETWORK_IDENTITY:
                        comp.SetData(NetworkIdentityData{});
                        break;
                    case ComponentType::PARALLAX_BG:
                        comp.SetData(ParallaxLayerData{});
                        break;
                    case ComponentType::TRIGGER_VOLUME:
                        comp.SetData(TriggerVolumeData{});
                        break;
                    case ComponentType::POST_PROCESS_VOLUME:
                        comp.SetData(PostProcessVolumeData{});
                        break;
                    case ComponentType::REFLECTION_PROBE:
                        comp.SetData(ReflectionProbeData{});
                        break;
                    case ComponentType::LIGHT_PROBE:
                        comp.SetData(LightProbeData{});
                        break;
                    case ComponentType::NAV_OBSTACLE:
                        comp.SetData(NavObstacleData{});
                        break;
                    case ComponentType::WATER_PLANE:
                        comp.SetData(WaterPlaneData{});
                        break;
                    case ComponentType::FOG_VOLUME:
                        comp.SetData(FogVolumeData{});
                        break;
                    case ComponentType::LOD_GROUP:
                        comp.SetData(LODGroupData{});
                        break;
                    case ComponentType::SPAWN_POINT:
                        comp.SetData(SpawnPointData{});
                        break;
                    case ComponentType::AUDIO_REVERB_ZONE:
                        comp.SetData(AudioReverbZoneData{});
                        break;
                    case ComponentType::WIND_ZONE:
                        comp.SetData(WindZoneData{});
                        break;
                    case ComponentType::PHYSICS_JOINT:
                        comp.SetData(PhysicsJointData{});
                        break;
                    case ComponentType::OCCLUDER:
                        comp.SetData(OccluderData{});
                        break;
                    case ComponentType::COVER_POINT:
                        comp.SetData(CoverPointData{});
                        break;
                    case ComponentType::TACTICAL_POINT:
                        comp.SetData(TacticalPointData{});
                        break;
                    case ComponentType::DESTRUCTIBLE:
                        comp.SetData(DestructibleData{});
                        break;
                    case ComponentType::CINEMATIC_TRIGGER:
                        comp.SetData(CinematicTriggerData{});
                        break;
                    case ComponentType::DIALOGUE_TRIGGER:
                        comp.SetData(DialogueTriggerData{});
                        break;
                    case ComponentType::AREA_BOUNDARY:
                        comp.SetData(AreaBoundaryData{});
                        break;
                    case ComponentType::BILLBOARD:
                        comp.SetData(BillboardData{});
                        break;
                    case ComponentType::AUDIO_LISTENER:
                        comp.SetData(AudioListenerData{});
                        break;
                    case ComponentType::CHARACTER_CONTROLLER:
                        comp.SetData(CharacterControllerData{});
                        break;
                    case ComponentType::NAV_REGION:
                        comp.SetData(NavRegionData{});
                        break;
                    case ComponentType::NAV_LINK:
                        comp.SetData(NavLinkData{});
                        break;
                    case ComponentType::SKYBOX:
                        comp.SetData(SkyboxData{});
                        break;
                    case ComponentType::CONSTANT_FORCE:
                        comp.SetData(ConstantForceData{});
                        break;
                    case ComponentType::FORCE_REGION:
                        comp.SetData(ForceRegionData{});
                        break;
                    case ComponentType::RAGDOLL:
                        comp.SetData(RagdollData{});
                        break;
                    case ComponentType::SOFT_BODY:
                        comp.SetData(SoftBodyData{});
                        break;
                    case ComponentType::VEHICLE:
                        comp.SetData(VehicleData{});
                        break;
                    case ComponentType::BUOYANCY_VOLUME:
                        comp.SetData(BuoyancyVolumeData{});
                        break;
                    case ComponentType::SPRING_ARM:
                        comp.SetData(SpringArmData{});
                        break;
                    case ComponentType::LINE_RENDERER:
                        comp.SetData(LineRendererData{});
                        break;
                    case ComponentType::TRAIL_RENDERER:
                        comp.SetData(TrailRendererData{});
                        break;
                    case ComponentType::TEXT_3D:
                        comp.SetData(Text3DData{});
                        break;
                    case ComponentType::FOLIAGE_VOLUME:
                        comp.SetData(FoliageVolumeData{});
                        break;
                    default:
                        break;
                    }

                    capturedScene->components.push_back(comp);
                }
            },
            [capturedScene, capturedID, type]()
            {
                SceneObject* o = capturedScene->FindObject(capturedID);
                if (o)
                {
                    auto& types = o->componentTypes;
                    types.erase(std::remove(types.begin(), types.end(), type), types.end());

                    // Remove component data
                    auto& comps = capturedScene->components;
                    comps.erase(std::remove_if(comps.begin(), comps.end(), [capturedID, type](const Component& c)
                                               { return c.objectID == capturedID && c.type == type; }),
                                comps.end());
                }
            },
            "Add Component"));
    }

    void InspectorPanel::RemoveComponent(ComponentType type)
    {
        if (!m_scene || m_inspectedObjectID == INVALID_OBJECT_ID)
        {
            return;
        }

        if (!HasComponent(type))
        {
            return;
        }

        SPARK_LOG_INFO(Spark::LogCategory::Editor, "Removing component type %d from object ID=%llu",
                       static_cast<int>(type), (unsigned long long)m_inspectedObjectID);

        const ObjectID capturedID = m_inspectedObjectID;
        SceneFile* capturedScene = m_scene;

        // Capture the component data for undo
        Component savedComp;
        for (auto& c : capturedScene->components)
        {
            if (c.objectID == capturedID && c.type == type)
            {
                savedComp = c;
                break;
            }
        }

        auto& history = Spark::Editor::CommandHistory::GetInstance();

        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
            [capturedScene, capturedID, type]()
            {
                SceneObject* o = capturedScene->FindObject(capturedID);
                if (o)
                {
                    auto& types = o->componentTypes;
                    types.erase(std::remove(types.begin(), types.end(), type), types.end());

                    auto& comps = capturedScene->components;
                    comps.erase(std::remove_if(comps.begin(), comps.end(), [capturedID, type](const Component& c)
                                               { return c.objectID == capturedID && c.type == type; }),
                                comps.end());
                }
            },
            [capturedScene, capturedID, type, savedComp]()
            {
                SceneObject* o = capturedScene->FindObject(capturedID);
                if (o)
                {
                    o->componentTypes.push_back(type);
                    capturedScene->components.push_back(savedComp);
                }
            },
            "Remove Component"));
    }

    // ============================================================================
    // Helper: find the Component record for the inspected object of given type
    // ============================================================================

    Component* InspectorPanel::FindComponent(SceneFile* scene, ObjectID objectID, ComponentType type)
    {
        if (!scene)
        {
            return nullptr;
        }
        for (auto& c : scene->components)
        {
            if (c.objectID == objectID && c.type == type)
            {
                return &c;
            }
        }
        return nullptr;
    }

    // ============================================================================
    // Drawing Helpers
    // ============================================================================


    // ============================================================================
    // Object Properties
    // ============================================================================

    void InspectorPanel::RenderObjectProperties()
    {
        SceneObject* obj = nullptr;
        if (m_scene && m_inspectedObjectID != INVALID_OBJECT_ID)
        {
            obj = m_scene->FindObject(m_inspectedObjectID);
        }

        if (Spark::Ui::SectionHeader("Object Properties", ICON_FA_CUBE, true))
        {
            ImGui::Indent(Spark::Ui::Px(4.0f));

            // Name editing
            char nameBuffer[256];
            if (obj)
            {
                strncpy(nameBuffer, obj->name.c_str(), sizeof(nameBuffer) - 1);
            }
            else
            {
                strncpy(nameBuffer, m_inspectedObject.c_str(), sizeof(nameBuffer) - 1);
            }
            nameBuffer[sizeof(nameBuffer) - 1] = '\0';

            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputText("##Name", nameBuffer, sizeof(nameBuffer), ImGuiInputTextFlags_EnterReturnsTrue))
            {
                if (obj)
                {
                    std::string oldName = obj->name;
                    std::string newName = nameBuffer;
                    SceneFile* capturedScene = m_scene;
                    ObjectID capturedID = m_inspectedObjectID;

                    auto& history = Spark::Editor::CommandHistory::GetInstance();
                    history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
                        [capturedScene, capturedID, newName]()
                        {
                            SceneObject* o = capturedScene->FindObject(capturedID);
                            if (o)
                            {
                                o->name = newName;
                            }
                        },
                        [capturedScene, capturedID, oldName]()
                        {
                            SceneObject* o = capturedScene->FindObject(capturedID);
                            if (o)
                            {
                                o->name = oldName;
                            }
                        },
                        "Rename '" + oldName + "' to '" + newName + "'"));

                    SPARK_LOG_DEBUG(Spark::LogCategory::Editor, "Inspector: renamed object to '%s'", newName.c_str());
                    m_inspectedObject = newName;
                }
                else
                {
                    m_inspectedObject = nameBuffer;
                }
            }

            // Active / Static checkboxes
            if (obj)
            {
                bool active = obj->active;
                if (ImGui::Checkbox("Active", &active))
                {
                    bool oldActive = obj->active;
                    SceneFile* capturedScene = m_scene;
                    ObjectID capturedID = m_inspectedObjectID;
                    auto& history = Spark::Editor::CommandHistory::GetInstance();
                    history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
                        [capturedScene, capturedID, active]()
                        {
                            SceneObject* o = capturedScene->FindObject(capturedID);
                            if (o)
                            {
                                o->active = active;
                            }
                        },
                        [capturedScene, capturedID, oldActive]()
                        {
                            SceneObject* o = capturedScene->FindObject(capturedID);
                            if (o)
                            {
                                o->active = oldActive;
                            }
                        },
                        active ? "Activate Object" : "Deactivate Object"));
                }
                ImGui::SameLine();
                bool isStatic = obj->staticObject;
                if (ImGui::Checkbox("Static", &isStatic))
                {
                    bool oldStatic = obj->staticObject;
                    SceneFile* capturedScene = m_scene;
                    ObjectID capturedID = m_inspectedObjectID;
                    auto& history = Spark::Editor::CommandHistory::GetInstance();
                    history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
                        [capturedScene, capturedID, isStatic]()
                        {
                            SceneObject* o = capturedScene->FindObject(capturedID);
                            if (o)
                            {
                                o->staticObject = isStatic;
                            }
                        },
                        [capturedScene, capturedID, oldStatic]()
                        {
                            SceneObject* o = capturedScene->FindObject(capturedID);
                            if (o)
                            {
                                o->staticObject = oldStatic;
                            }
                        },
                        isStatic ? "Set Static" : "Set Dynamic"));
                }
            }
            else
            {
                bool active = true;
                ImGui::Checkbox("Active", &active);
                ImGui::SameLine();
                bool isStatic = false;
                ImGui::Checkbox("Static", &isStatic);
            }

            // Tag and layer share a label/control grid that stacks in narrow docks.
            if (Spark::Ui::BeginPropertyGrid("##ObjectTagLayer"))
            {
                // Tag dropdown
                const char* tags[] = {"Default", "Player", "Enemy", "Weapon", "Terrain", "Trigger"};
                int currentTag = 0;
                if (obj)
                {
                    for (int i = 0; i < IM_ARRAYSIZE(tags); ++i)
                    {
                        if (obj->tag == tags[i])
                        {
                            currentTag = i;
                            break;
                        }
                    }
                }
                Spark::Ui::PropertyLabel("Tag");
                if (ImGui::Combo("##Tag", &currentTag, tags, IM_ARRAYSIZE(tags)))
                {
                    if (obj)
                    {
                        std::string oldTag = obj->tag;
                        std::string newTag = tags[currentTag];
                        SceneFile* capturedScene = m_scene;
                        ObjectID capturedID = m_inspectedObjectID;
                        auto& history = Spark::Editor::CommandHistory::GetInstance();
                        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
                            [capturedScene, capturedID, newTag]()
                            {
                                SceneObject* o = capturedScene->FindObject(capturedID);
                                if (o)
                                {
                                    o->tag = newTag;
                                }
                            },
                            [capturedScene, capturedID, oldTag]()
                            {
                                SceneObject* o = capturedScene->FindObject(capturedID);
                                if (o)
                                {
                                    o->tag = oldTag;
                                }
                            },
                            "Change Tag to " + newTag));
                    }
                }

                // Layer dropdown
                const char* layers[] = {"Default", "Ignore Raycast", "Water", "UI", "Ground", "Player"};
                int currentLayer = 0;
                if (obj)
                {
                    currentLayer = (std::min)(obj->layer, static_cast<int>(IM_ARRAYSIZE(layers) - 1));
                    currentLayer = (std::max)(currentLayer, 0);
                }
                Spark::Ui::PropertyLabel("Layer");
                if (ImGui::Combo("##Layer", &currentLayer, layers, IM_ARRAYSIZE(layers)))
                {
                    if (obj)
                    {
                        int oldLayer = obj->layer;
                        int newLayer = currentLayer;
                        SceneFile* capturedScene = m_scene;
                        ObjectID capturedID = m_inspectedObjectID;
                        auto& history = Spark::Editor::CommandHistory::GetInstance();
                        history.Execute(std::make_unique<Spark::Editor::LambdaCommand>(
                            [capturedScene, capturedID, newLayer]()
                            {
                                SceneObject* o = capturedScene->FindObject(capturedID);
                                if (o)
                                {
                                    o->layer = newLayer;
                                }
                            },
                            [capturedScene, capturedID, oldLayer]()
                            {
                                SceneObject* o = capturedScene->FindObject(capturedID);
                                if (o)
                                {
                                    o->layer = oldLayer;
                                }
                            },
                            "Change Layer"));
                    }
                }
                Spark::Ui::EndPropertyGrid();
            }
            ImGui::Unindent(Spark::Ui::Px(4.0f));
        }
    }

    // ============================================================================
    // Component List
    // ============================================================================

    void InspectorPanel::RenderComponentList()
    {
        RenderTransformComponent();

        if (HasComponent(ComponentType::MESH_RENDERER))
        {
            RenderMeshRendererComponent();
        }
        if (HasComponent(ComponentType::LIGHT))
        {
            RenderLightComponent();
        }
        if (HasComponent(ComponentType::CAMERA))
        {
            RenderCameraComponent();
        }
        if (HasComponent(ComponentType::RIGID_BODY))
        {
            RenderRigidBodyComponent();
        }
        if (HasComponent(ComponentType::COLLIDER))
        {
            RenderColliderComponent();
        }
        if (HasComponent(ComponentType::AUDIO_SOURCE))
        {
            RenderAudioSourceComponent();
        }
        if (HasComponent(ComponentType::TERRAIN))
        {
            RenderTerrainComponent();
        }

        // 2D / Sprite components
        if (HasComponent(ComponentType::SPRITE_RENDERER))
        {
            RenderSpriteRendererComponent();
        }
        if (HasComponent(ComponentType::SPRITE_ANIMATOR))
        {
            RenderSpriteAnimatorComponent();
        }
        if (HasComponent(ComponentType::CAMERA_2D))
        {
            RenderCamera2DComponent();
        }
        if (HasComponent(ComponentType::TILEMAP))
        {
            RenderTilemapComponent();
        }
        if (HasComponent(ComponentType::NINE_SLICE))
        {
            RenderNineSliceComponent();
        }
        if (HasComponent(ComponentType::PARALLAX_BG))
        {
            RenderParallaxBGComponent();
        }
        if (HasComponent(ComponentType::PIXEL_PERFECT))
        {
            RenderPixelPerfectComponent();
        }
        if (HasComponent(ComponentType::RIGID_BODY_2D))
        {
            RenderRigidBody2DComponent();
        }
        if (HasComponent(ComponentType::COLLIDER_2D))
        {
            RenderCollider2DComponent();
        }

        // Animation & Effects
        if (HasComponent(ComponentType::PARTICLE_SYSTEM))
        {
            RenderParticleEmitterComponent();
        }
        if (HasComponent(ComponentType::ANIMATION))
        {
            RenderAnimationControllerComponent();
        }
        if (HasComponent(ComponentType::SCRIPT))
        {
            RenderScriptComponent();
        }

        // Gameplay components
        if (HasComponent(ComponentType::HEALTH))
        {
            RenderHealthComponent();
        }
        if (HasComponent(ComponentType::AI_AGENT))
        {
            RenderAIAgentComponent();
        }
        if (HasComponent(ComponentType::SPLINE))
        {
            RenderSplineComponent();
        }
        if (HasComponent(ComponentType::SPLINE_FOLLOWER))
        {
            RenderSplineFollowerComponent();
        }
        if (HasComponent(ComponentType::DECAL))
        {
            RenderDecalComponent();
        }
        if (HasComponent(ComponentType::PROJECTILE))
        {
            RenderProjectileComponent();
        }
        if (HasComponent(ComponentType::INTERACTION))
        {
            RenderInteractionComponent();
        }
        if (HasComponent(ComponentType::WEATHER))
        {
            RenderWeatherComponent();
        }
        if (HasComponent(ComponentType::NETWORK_IDENTITY))
        {
            RenderNetworkIdentityComponent();
        }

        // Volumes & Probes (reflection-driven)
        if (HasComponent(ComponentType::TRIGGER_VOLUME))
        {
            RenderTriggerVolumeComponent();
        }
        if (HasComponent(ComponentType::POST_PROCESS_VOLUME))
        {
            RenderPostProcessVolumeComponent();
        }
        if (HasComponent(ComponentType::REFLECTION_PROBE))
        {
            RenderReflectionProbeComponent();
        }
        if (HasComponent(ComponentType::LIGHT_PROBE))
        {
            RenderLightProbeComponent();
        }
        if (HasComponent(ComponentType::NAV_OBSTACLE))
        {
            RenderNavObstacleComponent();
        }
        if (HasComponent(ComponentType::WATER_PLANE))
        {
            RenderWaterPlaneComponent();
        }
        if (HasComponent(ComponentType::FOG_VOLUME))
        {
            RenderFogVolumeComponent();
        }
        if (HasComponent(ComponentType::LOD_GROUP))
        {
            RenderLODGroupComponent();
        }
        if (HasComponent(ComponentType::SPAWN_POINT))
        {
            RenderSpawnPointComponent();
        }
        if (HasComponent(ComponentType::AUDIO_REVERB_ZONE))
        {
            RenderAudioReverbZoneComponent();
        }

        // Placement (reflection-driven)
        if (HasComponent(ComponentType::WIND_ZONE))
        {
            RenderWindZoneComponent();
        }
        if (HasComponent(ComponentType::BILLBOARD))
        {
            RenderBillboardComponent();
        }
        if (HasComponent(ComponentType::AUDIO_LISTENER))
        {
            RenderAudioListenerComponent();
        }
        if (HasComponent(ComponentType::CHARACTER_CONTROLLER))
        {
            RenderCharacterControllerComponent();
        }
        if (HasComponent(ComponentType::SKYBOX))
        {
            RenderSkyboxComponent();
        }
    }

    void InspectorPanel::RenderAddComponentMenu()
    {
        if (m_showAddComponentMenu)
        {
            ImGui::OpenPopup("AddComponentMenu");
        }

        if (ImGui::BeginPopup("AddComponentMenu"))
        {
            ImGui::Text(ICON_FA_SEARCH " Search Components");
            ImGui::Separator();

            if (ImGui::BeginMenu(ICON_FA_SHAPES " Rendering"))
            {
                if (ImGui::MenuItem("Mesh Renderer", nullptr, false, !HasComponent(ComponentType::MESH_RENDERER)))
                {
                    AddComponent(ComponentType::MESH_RENDERER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Particle System", nullptr, false, !HasComponent(ComponentType::PARTICLE_SYSTEM)))
                {
                    AddComponent(ComponentType::PARTICLE_SYSTEM);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Line Renderer", nullptr, false, !HasComponent(ComponentType::LINE_RENDERER)))
                {
                    AddComponent(ComponentType::LINE_RENDERER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Trail Renderer", nullptr, false, !HasComponent(ComponentType::TRAIL_RENDERER)))
                {
                    AddComponent(ComponentType::TRAIL_RENDERER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Text 3D", nullptr, false, !HasComponent(ComponentType::TEXT_3D)))
                {
                    AddComponent(ComponentType::TEXT_3D);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Skybox", nullptr, false, !HasComponent(ComponentType::SKYBOX)))
                {
                    AddComponent(ComponentType::SKYBOX);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_LIGHTBULB " Lighting"))
            {
                if (ImGui::MenuItem("Light", nullptr, false, !HasComponent(ComponentType::LIGHT)))
                {
                    AddComponent(ComponentType::LIGHT);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_CAMERA " Camera"))
            {
                if (ImGui::MenuItem("Camera", nullptr, false, !HasComponent(ComponentType::CAMERA)))
                {
                    AddComponent(ComponentType::CAMERA);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Spring Arm", nullptr, false, !HasComponent(ComponentType::SPRING_ARM)))
                {
                    AddComponent(ComponentType::SPRING_ARM);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_VECTOR_SQUARE " Physics"))
            {
                if (ImGui::MenuItem("Box Collider", nullptr, false, !HasComponent(ComponentType::COLLIDER)))
                {
                    AddComponent(ComponentType::COLLIDER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Rigidbody", nullptr, false, !HasComponent(ComponentType::RIGID_BODY)))
                {
                    AddComponent(ComponentType::RIGID_BODY);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Physics Joint", nullptr, false, !HasComponent(ComponentType::PHYSICS_JOINT)))
                {
                    AddComponent(ComponentType::PHYSICS_JOINT);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Character Controller", nullptr, false,
                                    !HasComponent(ComponentType::CHARACTER_CONTROLLER)))
                {
                    AddComponent(ComponentType::CHARACTER_CONTROLLER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Constant Force", nullptr, false, !HasComponent(ComponentType::CONSTANT_FORCE)))
                {
                    AddComponent(ComponentType::CONSTANT_FORCE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Ragdoll", nullptr, false, !HasComponent(ComponentType::RAGDOLL)))
                {
                    AddComponent(ComponentType::RAGDOLL);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Soft Body / Cloth", nullptr, false, !HasComponent(ComponentType::SOFT_BODY)))
                {
                    AddComponent(ComponentType::SOFT_BODY);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Vehicle", nullptr, false, !HasComponent(ComponentType::VEHICLE)))
                {
                    AddComponent(ComponentType::VEHICLE);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_CODE " Scripting"))
            {
                if (ImGui::MenuItem("Script", nullptr, false, !HasComponent(ComponentType::SCRIPT)))
                {
                    AddComponent(ComponentType::SCRIPT);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_VOLUME_UP " Audio"))
            {
                if (ImGui::MenuItem("Audio Source", nullptr, false, !HasComponent(ComponentType::AUDIO_SOURCE)))
                {
                    AddComponent(ComponentType::AUDIO_SOURCE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Audio Listener", nullptr, false, !HasComponent(ComponentType::AUDIO_LISTENER)))
                {
                    AddComponent(ComponentType::AUDIO_LISTENER);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_RUNNING " Animation"))
            {
                if (ImGui::MenuItem("Animation", nullptr, false, !HasComponent(ComponentType::ANIMATION)))
                {
                    AddComponent(ComponentType::ANIMATION);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_IMAGE " 2D / Sprites"))
            {
                if (ImGui::MenuItem("Sprite Renderer", nullptr, false, !HasComponent(ComponentType::SPRITE_RENDERER)))
                {
                    AddComponent(ComponentType::SPRITE_RENDERER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Sprite Animator", nullptr, false, !HasComponent(ComponentType::SPRITE_ANIMATOR)))
                {
                    AddComponent(ComponentType::SPRITE_ANIMATOR);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Tilemap", nullptr, false, !HasComponent(ComponentType::TILEMAP)))
                {
                    AddComponent(ComponentType::TILEMAP);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Camera 2D", nullptr, false, !HasComponent(ComponentType::CAMERA_2D)))
                {
                    AddComponent(ComponentType::CAMERA_2D);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Nine-Slice Sprite", nullptr, false, !HasComponent(ComponentType::NINE_SLICE)))
                {
                    AddComponent(ComponentType::NINE_SLICE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Parallax Background", nullptr, false, !HasComponent(ComponentType::PARALLAX_BG)))
                {
                    AddComponent(ComponentType::PARALLAX_BG);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Pixel Perfect", nullptr, false, !HasComponent(ComponentType::PIXEL_PERFECT)))
                {
                    AddComponent(ComponentType::PIXEL_PERFECT);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_VECTOR_SQUARE " Physics 2D"))
            {
                if (ImGui::MenuItem("Rigid Body 2D", nullptr, false, !HasComponent(ComponentType::RIGID_BODY_2D)))
                {
                    AddComponent(ComponentType::RIGID_BODY_2D);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Collider 2D", nullptr, false, !HasComponent(ComponentType::COLLIDER_2D)))
                {
                    AddComponent(ComponentType::COLLIDER_2D);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_MOUNTAIN " Terrain"))
            {
                if (ImGui::MenuItem("Terrain", nullptr, false, !HasComponent(ComponentType::TERRAIN)))
                {
                    AddComponent(ComponentType::TERRAIN);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_CUBE " Volumes"))
            {
                if (ImGui::MenuItem("Trigger Volume", nullptr, false, !HasComponent(ComponentType::TRIGGER_VOLUME)))
                {
                    AddComponent(ComponentType::TRIGGER_VOLUME);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Post-Process Volume", nullptr, false,
                                    !HasComponent(ComponentType::POST_PROCESS_VOLUME)))
                {
                    AddComponent(ComponentType::POST_PROCESS_VOLUME);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Fog Volume", nullptr, false, !HasComponent(ComponentType::FOG_VOLUME)))
                {
                    AddComponent(ComponentType::FOG_VOLUME);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Audio Reverb Zone", nullptr, false,
                                    !HasComponent(ComponentType::AUDIO_REVERB_ZONE)))
                {
                    AddComponent(ComponentType::AUDIO_REVERB_ZONE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Wind Zone", nullptr, false, !HasComponent(ComponentType::WIND_ZONE)))
                {
                    AddComponent(ComponentType::WIND_ZONE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Cinematic Trigger", nullptr, false,
                                    !HasComponent(ComponentType::CINEMATIC_TRIGGER)))
                {
                    AddComponent(ComponentType::CINEMATIC_TRIGGER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Area Boundary", nullptr, false, !HasComponent(ComponentType::AREA_BOUNDARY)))
                {
                    AddComponent(ComponentType::AREA_BOUNDARY);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Force Region", nullptr, false, !HasComponent(ComponentType::FORCE_REGION)))
                {
                    AddComponent(ComponentType::FORCE_REGION);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Buoyancy Volume", nullptr, false, !HasComponent(ComponentType::BUOYANCY_VOLUME)))
                {
                    AddComponent(ComponentType::BUOYANCY_VOLUME);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_LIGHTBULB " Probes"))
            {
                if (ImGui::MenuItem("Reflection Probe", nullptr, false, !HasComponent(ComponentType::REFLECTION_PROBE)))
                {
                    AddComponent(ComponentType::REFLECTION_PROBE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Light Probe", nullptr, false, !HasComponent(ComponentType::LIGHT_PROBE)))
                {
                    AddComponent(ComponentType::LIGHT_PROBE);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_WATER " Environment"))
            {
                if (ImGui::MenuItem("Water Plane", nullptr, false, !HasComponent(ComponentType::WATER_PLANE)))
                {
                    AddComponent(ComponentType::WATER_PLANE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("LOD Group", nullptr, false, !HasComponent(ComponentType::LOD_GROUP)))
                {
                    AddComponent(ComponentType::LOD_GROUP);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("NavMesh Obstacle", nullptr, false, !HasComponent(ComponentType::NAV_OBSTACLE)))
                {
                    AddComponent(ComponentType::NAV_OBSTACLE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Occluder", nullptr, false, !HasComponent(ComponentType::OCCLUDER)))
                {
                    AddComponent(ComponentType::OCCLUDER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Billboard", nullptr, false, !HasComponent(ComponentType::BILLBOARD)))
                {
                    AddComponent(ComponentType::BILLBOARD);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Foliage Volume", nullptr, false, !HasComponent(ComponentType::FOLIAGE_VOLUME)))
                {
                    AddComponent(ComponentType::FOLIAGE_VOLUME);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_HEART " Gameplay"))
            {
                if (ImGui::MenuItem("Health", nullptr, false, !HasComponent(ComponentType::HEALTH)))
                {
                    AddComponent(ComponentType::HEALTH);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Spawn Point", nullptr, false, !HasComponent(ComponentType::SPAWN_POINT)))
                {
                    AddComponent(ComponentType::SPAWN_POINT);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Interaction", nullptr, false, !HasComponent(ComponentType::INTERACTION)))
                {
                    AddComponent(ComponentType::INTERACTION);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Projectile", nullptr, false, !HasComponent(ComponentType::PROJECTILE)))
                {
                    AddComponent(ComponentType::PROJECTILE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Decal", nullptr, false, !HasComponent(ComponentType::DECAL)))
                {
                    AddComponent(ComponentType::DECAL);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Weather Zone", nullptr, false, !HasComponent(ComponentType::WEATHER)))
                {
                    AddComponent(ComponentType::WEATHER);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Destructible", nullptr, false, !HasComponent(ComponentType::DESTRUCTIBLE)))
                {
                    AddComponent(ComponentType::DESTRUCTIBLE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Dialogue Trigger", nullptr, false, !HasComponent(ComponentType::DIALOGUE_TRIGGER)))
                {
                    AddComponent(ComponentType::DIALOGUE_TRIGGER);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_BRAIN " AI"))
            {
                if (ImGui::MenuItem("AI Agent", nullptr, false, !HasComponent(ComponentType::AI_AGENT)))
                {
                    AddComponent(ComponentType::AI_AGENT);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Cover Point", nullptr, false, !HasComponent(ComponentType::COVER_POINT)))
                {
                    AddComponent(ComponentType::COVER_POINT);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Tactical Point", nullptr, false, !HasComponent(ComponentType::TACTICAL_POINT)))
                {
                    AddComponent(ComponentType::TACTICAL_POINT);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Nav Region", nullptr, false, !HasComponent(ComponentType::NAV_REGION)))
                {
                    AddComponent(ComponentType::NAV_REGION);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Nav Link", nullptr, false, !HasComponent(ComponentType::NAV_LINK)))
                {
                    AddComponent(ComponentType::NAV_LINK);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_BEZIER_CURVE " Splines"))
            {
                if (ImGui::MenuItem("Spline", nullptr, false, !HasComponent(ComponentType::SPLINE)))
                {
                    AddComponent(ComponentType::SPLINE);
                    m_showAddComponentMenu = false;
                }
                if (ImGui::MenuItem("Spline Follower", nullptr, false, !HasComponent(ComponentType::SPLINE_FOLLOWER)))
                {
                    AddComponent(ComponentType::SPLINE_FOLLOWER);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_NETWORK_WIRED " Networking"))
            {
                if (ImGui::MenuItem("Network Identity", nullptr, false, !HasComponent(ComponentType::NETWORK_IDENTITY)))
                {
                    AddComponent(ComponentType::NETWORK_IDENTITY);
                    m_showAddComponentMenu = false;
                }
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }
    }

    // ============================================================================
    // World-backed ECS Inspector (Unit C3)
    // ============================================================================

    namespace
    {
        const char* ComponentIconForType(std::string_view type)
        {
            if (type.find("Name") != std::string_view::npos)
            {
                return ICON_FA_BOOKMARK;
            }
            if (type == "Transform")
            {
                return ICON_FA_ARROWS_ALT;
            }
            if (type.find("Mesh") != std::string_view::npos)
            {
                return ICON_FA_CUBE;
            }
            if (type.find("Sprite") != std::string_view::npos)
            {
                return ICON_FA_IMAGE;
            }
            if (type.find("Camera") != std::string_view::npos)
            {
                return ICON_FA_CAMERA;
            }
            if (type.find("Light") != std::string_view::npos)
            {
                return ICON_FA_SUN;
            }
            if (type.find("Audio") != std::string_view::npos)
            {
                return ICON_FA_VOLUME_UP;
            }
            if (type.find("Rigid") != std::string_view::npos || type.find("Collider") != std::string_view::npos ||
                type.find("Physics") != std::string_view::npos)
            {
                return ICON_FA_ATOM;
            }
            if (type.find("Spawn") != std::string_view::npos)
            {
                return ICON_FA_FLAG;
            }
            if (type.find("AI") != std::string_view::npos || type.find("Nav") != std::string_view::npos)
            {
                return ICON_FA_BRAIN;
            }
            if (type.find("Script") != std::string_view::npos)
            {
                return ICON_FA_CODE;
            }
            if (type.find("Health") != std::string_view::npos)
            {
                return ICON_FA_HEART;
            }
            if (type.find("Network") != std::string_view::npos)
            {
                return ICON_FA_NETWORK_WIRED;
            }
            return ICON_FA_PUZZLE_PIECE;
        }
    } // namespace

    void InspectorPanel::ResetLocalTransform(::World& world, ::EntityID entity)
    {
        FlushPendingWorldEdit();
        m_resetRecorded = false;
        const std::string before = m_editorUI ? m_editorUI->CaptureDocumentSnapshot() : std::string{};
        if (before.empty() || !world.GetRegistry().valid(entity))
        {
            return;
        }
        auto* transform = world.GetComponent<::Transform>(entity);
        if (!transform)
        {
            return;
        }
        // Reset local fields only. Replacing the component would sever parent and child links.
        const auto position = transform->position;
        const auto rotation = transform->rotation;
        const auto scale = transform->scale;
        const ::Transform defaults{};
        transform->position = defaults.position;
        transform->rotation = defaults.rotation;
        transform->scale = defaults.scale;
        m_resetRecorded = m_editorUI->RecordAppliedDocumentMutation(before, "Reset local transform");
        // Recording can replace the registry. Never retain a component pointer across it.
        if (!m_resetRecorded && world.GetRegistry().valid(entity))
        {
            if (auto* current = world.GetComponent<::Transform>(entity))
            {
                current->position = position;
                current->rotation = rotation;
                current->scale = scale;
            }
        }
    }

    void InspectorPanel::RenderWorldBackedInspector(::World* world, ::EntityID entity)
    {
        namespace Ui = Spark::Ui;
        const uint32_t rawEntity = static_cast<uint32_t>(entity);
        // A gesture still open on a previously inspected entity (selection
        // just moved) is recorded before this entity's fields can change.
        if (m_pendingWorldEdit.HasPending() && m_pendingWorldEdit.PendingEntity() != entity)
        {
            SettlePendingWorldEdit();
        }
        m_worldRenderedEntity = entity;

        auto& factory = Spark::ComponentFactory::Get();
        auto& typeRegistry = Spark::TypeRegistry::Get();

        const auto names = factory.GetRegisteredNames();
        std::size_t attachedCount = 0;
        for (const std::string& type : names)
        {
            if (factory.HasComponent(type, world, rawEntity))
            {
                ++attachedCount;
            }
        }

        ImGui::PushID(world);
        ImGui::PushID(static_cast<int>(rawEntity));
        const auto identityAction = Outliner::Identity(*world, entity, attachedCount);
        ImGui::PopID();
        ImGui::PopID();
        Ui::ClearableSearchField("##AttachedComponents", m_attachedFilter, sizeof(m_attachedFilter),
                                 "Filter attached components");
        bool anyVisible = false;
        for (const std::string& type : names)
        {
            if (!Ui::ContainsIgnoreCase(type, m_attachedFilter) || !factory.HasComponent(type, world, rawEntity))
            {
                continue;
            }
            anyVisible = true;
            ImGui::PushID(type.c_str());
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Ui::Px(Ui::ActiveTokens().metrics.rCard));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, Ui::Px2(6.0f, 5.0f));
            const bool visible = ImGui::BeginChild("##ComponentCard", ImVec2(0, 0),
                                                   ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders);
            ImGui::PopStyleVar(2);
            if (!visible)
            {
                ImGui::EndChild();
                ImGui::PopID();
                continue;
            }
            // Keep one child window per component type. Only its controls belong to the current entity.
            ImGui::PushID(world);
            ImGui::PushID(static_cast<int>(rawEntity));
            const bool canRemove = (type != "NameComponent" && type != "Transform");
            const bool sectionOpen = Spark::Ui::SectionHeader(type.c_str(), ComponentIconForType(type), true);
            bool requestRemove = false;
            if (canRemove && ImGui::BeginPopupContextItem("##WorldCompHeaderCtx"))
            {
                if (ImGui::MenuItem(ICON_FA_TRASH "  Remove Component"))
                {
                    requestRemove = true;
                }
                ImGui::EndPopup();
            }

            if (sectionOpen)
            {
                void* comp = factory.GetComponentRaw(type, world, rawEntity);
                const Spark::TypeInfo* ti = typeRegistry.FindTypeByName(type);
                if (comp && ti)
                {
                    ImGui::Indent(Spark::Ui::Px(4.0f));
                    // Only the first change of a gesture needs the pre-edit
                    // snapshot; skip the serialization while one is pending.
                    const std::string before = (m_editorUI && !m_pendingWorldEdit.HasPending())
                                                   ? m_editorUI->CaptureDocumentSnapshot()
                                                   : std::string{};
                    // An asset dropped on a path field is only captured while
                    // the fields render: applying it replaces the registry and
                    // would leave `comp` dangling for the remaining fields.
                    std::string droppedField;
                    std::string droppedReference;
                    const bool changed = RenderReflectedFields(
                        comp, ti->fields,
                        [&type, &droppedField, &droppedReference](const Spark::FieldInfo& field)
                        {
                            const std::optional<EditorAssetKind> kind = AssetKindForField(type, field.fieldName);
                            if (!kind || field.readOnly || !ImGui::BeginDragDropTarget())
                            {
                                return;
                            }
                            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragPayloadType))
                            {
                                std::string reference;
                                if (DecodeAssetDragPayload(payload->Data, payload->DataSize, *kind, reference))
                                {
                                    droppedField = field.fieldName;
                                    droppedReference = std::move(reference);
                                }
                            }
                            ImGui::EndDragDropTarget();
                        });
                    if (changed)
                    {
                        m_pendingWorldEdit.NoteChange(world, entity, before, "Edit " + type,
                                                      static_cast<uint32_t>(ImGui::GetActiveID()),
                                                      Spark::Editor::CommandHistory::GetInstance().GetEditSequence());
                    }
                    if (!droppedField.empty() && m_editorUI)
                    {
                        // An open typing gesture is recorded first, so it and
                        // the drop undo as two steps in reverse order.
                        FlushPendingWorldEdit();
                        const AssetDropResult result = ApplyWorldAssetDrop(
                            *world, entity, type, droppedField, droppedReference,
                            [this]() { return m_editorUI->CaptureDocumentSnapshot(); }, WorldEditCommitter());
                        if (result == AssetDropResult::Rejected || result == AssetDropResult::NoComponent)
                        {
                            SPARK_LOG_WARN(Spark::LogCategory::Editor, "Inspector: asset drop onto %s.%s was rejected",
                                           type.c_str(), droppedField.c_str());
                        }
                    }

                    if (type == "Transform")
                    {
                        if (Ui::SecondaryButton("Reset local transform"))
                        {
                            ResetLocalTransform(*world, entity);
                            // Commit restores the registry synchronously and clears per-entity feedback.
                            m_resetEntity = entity;
                            m_resetUntil = ImGui::GetTime() + 3.0;
                        }
                        if (m_resetEntity == entity && ImGui::GetTime() < m_resetUntil)
                        {
                            if (m_resetRecorded)
                            {
                                Ui::StatusText(Ui::Status::Success, "Transform reset");
                                ImGui::SameLine();
                                Ui::KeyHint("Ctrl+Z");
                            }
                            else
                            {
                                Ui::StatusText(Ui::Status::Info, "No changes recorded");
                            }
                        }
                    }

                    if (canRemove)
                    {
                        ImGui::Dummy(Spark::Ui::Px2(0.0f, 3.0f));
                        const std::string removeLabel = std::string(ICON_FA_TRASH "  Remove##") + type;
                        const float removeW =
                            ImGui::CalcTextSize(ICON_FA_TRASH "  Remove").x + ImGui::GetStyle().FramePadding.x * 2.4f;
                        const float availW = ImGui::GetContentRegionAvail().x;
                        if (availW > removeW)
                        {
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + availW - removeW);
                        }
                        if (Spark::Ui::DangerButton(removeLabel.c_str(), ImVec2(removeW, 0.0f)))
                        {
                            requestRemove = true;
                        }
                        ImGui::Dummy(Spark::Ui::Px2(0.0f, 2.0f));
                    }
                    ImGui::Unindent(Spark::Ui::Px(4.0f));
                }
                else
                {
                    Spark::Ui::StatusText(Spark::Ui::Status::Warning, "No reflection data registered for '%s'",
                                          type.c_str());
                }
            }

            ImGui::PopID();
            ImGui::PopID();
            ImGui::EndChild();
            if (requestRemove)
            {
                FlushPendingWorldEdit();
                const std::string removeBefore = m_editorUI ? m_editorUI->CaptureDocumentSnapshot() : std::string{};
                if (factory.RemoveComponent(type, world, rawEntity) && m_editorUI)
                {
                    m_editorUI->RecordAppliedDocumentMutation(removeBefore, "Remove " + type);
                }
                ImGui::PopID();
                continue;
            }
            ImGui::PopID();
        }

        if (!anyVisible && m_attachedFilter[0] != '\0')
        {
            Ui::SecondaryText("No matching components");
            if (Ui::SecondaryButton("Clear filter###ResetAttached"))
            {
                m_attachedFilter[0] = '\0';
            }
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        float btnWidth = ImGui::GetContentRegionAvail().x;
        if (Spark::Ui::PrimaryButton(ICON_FA_PLUS "  Add Component##World", ImVec2(btnWidth, Spark::Ui::Px(32.0f))))
        {
            m_worldComponentFilter[0] = '\0';
            m_showWorldAddComponentMenu = true;
        }

        if (m_showWorldAddComponentMenu)
        {
            RenderWorldAddComponentMenu(world, entity);
        }
        if (identityAction != Outliner::Action::NoAction)
        {
            FlushPendingWorldEdit();
            Outliner::ApplyIdentity(m_editorUI, world, entity, identityAction);
        }
    }

    void InspectorPanel::RenderWorldAddComponentMenu(::World* world, ::EntityID entity)
    {
        if (m_showWorldAddComponentMenu)
        {
            ImGui::OpenPopup("WorldAddComponentMenu");
        }

        ImGui::SetNextWindowSize(Spark::Ui::Px2(280.0f, 320.0f), ImGuiCond_Appearing);
        if (ImGui::BeginPopup("WorldAddComponentMenu"))
        {
            Spark::Ui::ClearableSearchField("##WorldCompFilter", m_worldComponentFilter, sizeof(m_worldComponentFilter),
                                            "Filter components...");
            ImGui::Separator();

            auto& factory = Spark::ComponentFactory::Get();
            const uint32_t rawEntity = static_cast<uint32_t>(entity);

            std::vector<std::string> names = factory.GetRegisteredNames();
            std::sort(names.begin(), names.end());

            if (ImGui::BeginChild("##WorldCompScroll"))
            {
                for (const std::string& type : names)
                {
                    if (!Spark::Ui::ContainsIgnoreCase(type, m_worldComponentFilter))
                    {
                        continue;
                    }
                    bool has = factory.HasComponent(type, world, rawEntity);
                    const std::string itemLabel = std::string(ComponentIconForType(type)) + "  " + type;
                    if (ImGui::MenuItem(itemLabel.c_str(), nullptr, false, !has))
                    {
                        FlushPendingWorldEdit();
                        const std::string before = m_editorUI ? m_editorUI->CaptureDocumentSnapshot() : std::string{};
                        if (factory.AddComponent(type, world, rawEntity) && m_editorUI)
                        {
                            m_editorUI->RecordAppliedDocumentMutation(before, "Add " + type);
                        }
                        m_showWorldAddComponentMenu = false;
                        ImGui::CloseCurrentPopup();
                    }
                }
            }
            ImGui::EndChild();

            ImGui::EndPopup();
        }
        else
        {
            // Popup was dismissed by clicking elsewhere (ImGui closes it
            // internally) — clear our flag so the next "Add Component"
            // click reopens it instead of no-opping.
            m_showWorldAddComponentMenu = false;
        }
    }

} // namespace SparkEditor
