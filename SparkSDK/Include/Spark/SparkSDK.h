/**
 * @file SparkSDK.h
 * @brief Master include for the Spark Engine SDK
 *
 * Game modules can include this single header to get the full SDK surface:
 *   - IModule interface, ModuleInfo struct, and lifecycle hooks
 *   - IEngineContext service locator and ITemplateSceneService
 *   - ILogger logging interface
 *   - IConsole console command registration
 *   - IStateValidation ECS invalid-state rule registration
 *   - SPARK_IMPLEMENT_MODULE macro
 *   - Version and compatibility utilities
 *   - Export macros
 *   - Common math types (Vec3, Quat, Color, Mat4x4, AABB, Ray)
 *   - Input types (MouseButton, GamepadButton, InputAction)
 *   - Shared gameplay identifiers (player classes, damage, vehicles, interactions)
 *   - Event types for pub/sub messaging
 */

#pragma once

#include "Version.h"
#include "SparkExport.h"
#include "IEngineContext.h"
#include "ITemplateSceneService.h"
#include "TemplateHud.h"
#include "IModule.h"
#include "ILogger.h"
#include "IConsole.h"
#include "IStateValidation.h"
#include "ModuleABI.h"
#include "PluginABI.h"
#include "ModuleRegistry.h"
#include "MathTypes.h"
#include "InputTypes.h"
#include "EventTypes.h"
#include "GameTypes.h"
