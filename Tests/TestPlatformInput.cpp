// TestPlatformInput.cpp - Tests for Spark::Input::InputActionMap
#include "TestFramework.h"
#include "Input/PlatformInput.h"

using namespace Spark::Input;

// ============================================================================
// RegisterAction and GetAction
// ============================================================================

TEST(PlatformInput_RegisterAction_GetAction)
{
    InputActionMap map;
    map.RegisterAction("Jump", PlatformKeyCode::Space);

    const auto* action = map.GetAction("Jump");
    ASSERT_TRUE(action != nullptr);
    EXPECT_TRUE(action->name == "Jump");
    EXPECT_EQ(static_cast<uint16_t>(action->primaryKey), static_cast<uint16_t>(PlatformKeyCode::Space));
    EXPECT_EQ(static_cast<uint16_t>(action->secondaryKey), static_cast<uint16_t>(PlatformKeyCode::None));
}

TEST(PlatformInput_RegisterAction_WithSecondaryKey)
{
    InputActionMap map;
    map.RegisterAction("Fire", PlatformKeyCode::Mouse_Left, PlatformKeyCode::Gamepad_RT);

    const auto* action = map.GetAction("Fire");
    ASSERT_TRUE(action != nullptr);
    EXPECT_EQ(static_cast<uint16_t>(action->primaryKey), static_cast<uint16_t>(PlatformKeyCode::Mouse_Left));
    EXPECT_EQ(static_cast<uint16_t>(action->secondaryKey), static_cast<uint16_t>(PlatformKeyCode::Gamepad_RT));
}

TEST(PlatformInput_GetAction_NonExistent_ReturnsNull)
{
    InputActionMap map;
    const auto* action = map.GetAction("Nonexistent");
    EXPECT_TRUE(action == nullptr);
}

// ============================================================================
// IsActionPressed with no backend
// ============================================================================

TEST(PlatformInput_IsActionPressed_NoBackend_ReturnsFalse)
{
    InputActionMap map;
    map.RegisterAction("Jump", PlatformKeyCode::Space);

    // Without calling UpdateActions, isPressed stays false
    EXPECT_FALSE(map.IsActionPressed("Jump"));
}

TEST(PlatformInput_IsActionPressed_WithNullBackend_ReturnsFalse)
{
    InputActionMap map;
    map.RegisterAction("Jump", PlatformKeyCode::Space);

    NullInputBackend nullBackend;
    nullBackend.Initialize();
    map.UpdateActions(nullBackend);

    // NullInputBackend always returns false for IsKeyDown
    EXPECT_FALSE(map.IsActionPressed("Jump"));
}

// ============================================================================
// RemoveAction
// ============================================================================

TEST(PlatformInput_RemoveAction)
{
    InputActionMap map;
    map.RegisterAction("Jump", PlatformKeyCode::Space);
    EXPECT_TRUE(map.GetAction("Jump") != nullptr);

    map.RemoveAction("Jump");
    EXPECT_TRUE(map.GetAction("Jump") == nullptr);
}

TEST(PlatformInput_RemoveAction_NonExistent_NoError)
{
    InputActionMap map;
    // Should not crash or error
    map.RemoveAction("Nonexistent");
    EXPECT_TRUE(map.GetAllActions().empty());
}

// ============================================================================
// GetAllActions
// ============================================================================

TEST(PlatformInput_GetAllActions_ReturnsRegistered)
{
    InputActionMap map;
    map.RegisterAction("Jump", PlatformKeyCode::Space);
    map.RegisterAction("Fire", PlatformKeyCode::Mouse_Left);
    map.RegisterAction("Crouch", PlatformKeyCode::Ctrl);

    const auto& all = map.GetAllActions();
    EXPECT_EQ(all.size(), 3u);
    EXPECT_TRUE(all.find("Jump") != all.end());
    EXPECT_TRUE(all.find("Fire") != all.end());
    EXPECT_TRUE(all.find("Crouch") != all.end());
}

TEST(PlatformInput_GetAllActions_EmptyByDefault)
{
    InputActionMap map;
    EXPECT_TRUE(map.GetAllActions().empty());
}

// ============================================================================
// SaveToConfig / LoadFromConfig roundtrip
// ============================================================================

TEST(PlatformInput_SaveLoad_Roundtrip)
{
    InputActionMap original;
    original.RegisterAction("Jump", PlatformKeyCode::Space);
    original.RegisterAction("Fire", PlatformKeyCode::Mouse_Left, PlatformKeyCode::Gamepad_RT);

    std::string config = original.SaveToConfig();
    EXPECT_FALSE(config.empty());

    InputActionMap loaded;
    loaded.LoadFromConfig(config);

    const auto* jump = loaded.GetAction("Jump");
    ASSERT_TRUE(jump != nullptr);
    EXPECT_EQ(static_cast<uint16_t>(jump->primaryKey), static_cast<uint16_t>(PlatformKeyCode::Space));

    const auto* fire = loaded.GetAction("Fire");
    ASSERT_TRUE(fire != nullptr);
    EXPECT_EQ(static_cast<uint16_t>(fire->primaryKey), static_cast<uint16_t>(PlatformKeyCode::Mouse_Left));
    EXPECT_EQ(static_cast<uint16_t>(fire->secondaryKey), static_cast<uint16_t>(PlatformKeyCode::Gamepad_RT));
}

TEST(PlatformInput_SaveToConfig_ContainsActionNames)
{
    InputActionMap map;
    map.RegisterAction("MoveForward", PlatformKeyCode::W);
    map.RegisterAction("MoveBack", PlatformKeyCode::S);

    std::string config = map.SaveToConfig();
    EXPECT_STR_CONTAINS(config, "MoveForward");
    EXPECT_STR_CONTAINS(config, "MoveBack");
    EXPECT_STR_CONTAINS(config, "primary");
    EXPECT_STR_CONTAINS(config, "secondary");
}

TEST(PlatformInput_LoadFromConfig_ExactNumericGrammar)
{
    InputActionMap map;
    map.LoadFromConfig(R"({"Jump":{"primary":1,"secondary":2,"deadzone":2.5E-1},)"
                       R"("Fire":{"primary":3,"secondary":0,"deadzone":0.05e+1 }})");
    ASSERT_TRUE(map.GetAction("Jump") != nullptr);
    ASSERT_TRUE(map.GetAction("Fire") != nullptr);
    EXPECT_EQ(map.GetAction("Jump")->deadzone, 0.25f);
    EXPECT_EQ(map.GetAction("Fire")->deadzone, 0.5f);

    for (const char* bad : {"1.", "1.e-1", ".5", "+0.5", "00.5", "0e", "0e+", "1e999", "1e-999", "0x1p-1", "0.4tail",
                            "nan", "inf", "-0.1", "1.1"})
    {
        const std::string prefix = R"({"Jump":{"primary":4,"secondary":0,"deadzone":0.75},)"
                                   R"("Bad":{"primary":3,"secondary":0,"deadzone":)";
        map.LoadFromConfig(prefix + bad + "}}");
        EXPECT_TRUE(map.GetAction("Bad") == nullptr);
        EXPECT_EQ(map.GetAction("Jump")->deadzone, 0.25f);
    }

    // Key codes are unsigned integers even if a floating token represents a whole number.
    map.LoadFromConfig(R"({"Jump":{"primary":2.0,"secondary":0,"deadzone":1}})");
    map.LoadFromConfig(R"({"Jump":{"primary":2,"secondary":1e0,"deadzone":1}})");
    EXPECT_TRUE(map.GetAction("Jump")->primaryKey == PlatformKeyCode::A);
    EXPECT_TRUE(map.GetAction("Jump")->secondaryKey == PlatformKeyCode::B);
}
