#!/usr/bin/env python3
"""Regression fixtures for tools/check-wiring.sh. No checkout or compiler needed."""

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import check_wiring as wiring


class CheckWiring(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="Spark wiring ")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.engine = self.root / "SparkEngine/Source"
        self.editor = self.root / "SparkEditor/Source"
        self.inventory = self.root / "tools/wiring-callers.json"
        self.set_inventory([])
        self.engine.mkdir(parents=True)
        self.editor.mkdir(parents=True)
        for file in wiring.STARTUP_FILES:
            self.write(self.root, file, "// startup source")
        self.write(self.editor, "Panel.h", "struct Panel { bool Initialize() { return true; } };")
        self.write(self.editor, "Factory.cpp", "void open() { auto p = std::make_shared<Panel>(); }")
        self.write(self.engine, "Clock.h", """
            namespace Spark {
                struct IClock { virtual bool Initialize() = 0; };
                class SPARK_API Clock final : public IClock {
                    struct Options { int rate; };
                    bool Initialize(float step = 0.0f);
                };
            }
        """)
        self.write(self.engine, "Clock.cpp", "bool Spark::Clock::Initialize(float) { return true; }")

    def set_inventory(self, gaps, startup=None, tokens=None):
        self.write(self.root, "tools/wiring-callers.json", json.dumps({
            "base": "a" * 40,
            "startup_base": "b" * 40,
            "missing_callers": gaps,
            "startup_references": startup or [],
            "startup_token_only": tokens or [],
        }))

    def write(self, folder, name, text):
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def check(self, expected, strict=False):
        output = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            result = wiring.check(self.root, strict=strict)
        self.assertEqual(result, expected, output.getvalue())
        return output.getvalue()

    def test_implementation_is_not_a_separate_caller(self):
        self.assertIn("1 new", self.check(1))
        self.set_inventory(["SparkEngine/Source/Clock.h:Spark::Clock"])
        self.assertIn("INHERITED", self.check(0))
        self.assertIn("Clock", self.check(1, strict=True))

    def test_inventory_rejects_stale_gaps_and_equal_count_substitutions(self):
        self.set_inventory(["SparkEngine/Source/Clock.h:Spark::Other"])
        self.assertIn("1 new, 1 stale", self.check(1))
        self.set_inventory(["SparkEngine/Source/Clock.h:Spark::Clock"])
        self.write(self.engine, "Startup.cpp", "Spark::Clock t; t.Initialize();")
        self.assertIn("0 new, 1 stale", self.check(1))

    def test_separate_inline_startup_and_alias(self):
        self.write(self.engine, "Startup.h",
                   "inline void Boot() { auto& t = Spark::Clock::GetInstance(); t.Initialize(); }")
        self.assertIn("2 systems", self.check(0, strict=True))

    def test_address_of_singleton_then_pointer_initialize(self):
        self.write(self.editor, "Core/EditorUI.cpp",
                   "m_crashHandler = &Spark::Clock::GetInstance(); m_crashHandler->Initialize(path);")
        self.set_inventory([], startup=["SparkEngine/Source/Clock.h:Spark::Clock"])
        self.assertIn("0 lost", self.check(0, strict=True))

        self.write(self.editor, "Core/EditorUI.cpp", "m_crashHandler = &Spark::Clock::GetInstance();")
        self.assertIn("1 new", self.check(1))

    def test_startup_loss_is_not_hidden_by_an_unrelated_factory(self):
        self.set_inventory([], startup=["SparkEngine/Source/Clock.h:Spark::Clock"])
        self.write(self.engine, "Factory.cpp", "auto clock = std::make_unique<Spark::Clock>();")
        self.write(self.engine, "Core/EngineContext.h", "Spark::Clock* clock;")
        self.assertIn("0 lost", self.check(0))
        for replacement in ("// Clock", '#include "Clock.h"', 'auto label = "Clock";',
                            "Foreign::Clock* clock;", "class Clock;", "struct OtherClock {};"):
            with self.subTest(replacement=replacement):
                self.write(self.engine, "Core/EngineContext.h", replacement)
                self.assertIn("lost startup code reference", self.check(1))

    def test_missing_startup_file_fails_closed(self):
        self.write(self.engine, "Startup.cpp", "Spark::Clock t; t.Initialize();")
        self.assertEqual(len(wiring.STARTUP_FILES), 8)
        for path in wiring.STARTUP_FILES:
            original = self.root / path
            moved = original.with_suffix(".missing")
            original.rename(moved)
            self.check(2)
            moved.rename(original)

    def test_legacy_token_floor_is_independent_of_caller_inventory(self):
        key = "SparkEngine/Source/Clock.h:Spark::Clock"
        self.set_inventory([key], tokens=[key])
        self.write(self.engine, "Core/SparkEngine.cpp", '#include "Clock.h"')
        self.assertIn("1 token-only", self.check(0))
        self.write(self.engine, "Core/SparkEngine.cpp", "int unrelated;")
        self.assertIn("lost legacy startup token", self.check(1))

    def test_inline_implementation_alone_is_not_wiring(self):
        self.write(self.editor, "Factory.cpp", "int unrelated;")
        self.assertIn("Panel", self.check(1))

    def test_inventory_does_not_waive_missing_production_references(self):
        self.set_inventory(["SparkEngine/Source/Clock.h:Spark::Clock"])
        self.write(self.engine, "Clock.cpp", "int unrelated;")
        self.assertIn("missing production references", self.check(1))

    def test_missing_and_malformed_inventory_fail_closed(self):
        self.inventory.rename(self.root / "missing.json")
        self.check(2)
        self.set_inventory(["duplicate", "duplicate"])
        self.check(2)

    def test_same_name_in_another_namespace_does_not_supply_a_caller(self):
        self.write(self.engine, "Alt.h", "namespace Alt { struct Clock { void Initialize() {} }; }")
        self.write(self.engine, "Startup.cpp", "Spark::Clock::GetInstance().Initialize();")
        self.assertIn("Alt::Clock", self.check(1))

    def test_wrong_qualifier_with_no_other_local_declaration(self):
        self.write(self.engine, "Startup.cpp", "Foreign::Clock::GetInstance().Initialize();")
        self.assertIn("Spark::Clock", self.check(1))

    def test_static_call_in_condition_is_not_a_method_definition(self):
        self.write(self.engine, "Clock.h", "namespace Spark { struct Clock { static bool Initialize(); }; }")
        self.write(self.engine, "Clock.cpp", "bool Spark::Clock::Initialize() { return true; }")
        self.write(self.engine, "Startup.cpp", "void boot() { if (Spark::Clock::Initialize()) {} }")
        self.assertIn("2 systems", self.check(0, strict=True))

    def test_nested_owner_pure_interface_and_real_lifecycle_caller(self):
        self.write(self.engine, "Core/Lifecycle/GameplayLifecycleShared.cpp",
                   "void Boot() { Spark::Clock::GetInstance().Initialize(); }")
        self.assertIn("2 systems", self.check(0, strict=True))

    def test_unrelated_mentions_do_not_supply_a_caller(self):
        self.write(self.engine, "Startup.cpp", '''
            #include "Clock.h"
            // Clock::GetInstance().Initialize();
            /* Clock clock; clock.Initialize(); */
            const char* p = R"tag(Clock::GetInstance().Initialize())tag";
            class Clock;
            AlarmClock timer; timer.Initialize();
        ''')
        self.write(self.engine, "Tests/Boot.cpp", "Clock t; t.Initialize();")
        self.write(self.engine, "ThirdParty/Boot.cpp", "Clock t; t.Initialize();")
        self.assertIn("Clock", self.check(1, strict=True))

    def test_missing_implementation_reference_blocks_even_without_strict(self):
        self.write(self.engine, "Clock.cpp", '#include <Core/Clock.h>\n// Clock\nclass Clock;\n')
        self.assertIn("Clock", self.check(1))

    def test_multiple_owners_in_one_header_and_inline_initializer(self):
        self.write(self.engine, "Clock.h", """
            struct A { void Initialize(const Config& c = {}) {} };
            struct B { virtual void Initialize() = 0; };
            class C { public: int Initialize(); };
        """)
        self.write(self.engine, "Clock.cpp", "void boot() { A a; a.Initialize(); }")
        self.assertIn("C (SparkEngine/Source/Clock.h)", self.check(1))
        self.write(self.engine, "Startup.mm", "int C::Initialize() { return 0; }")
        self.write(self.engine, "Other.cpp", "void start(C* c) { c->Initialize(); }")
        self.assertIn("3 systems", self.check(0, strict=True))

    def test_empty_scan_and_missing_roots_fail_closed(self):
        self.write(self.engine, "Clock.h", "class Empty {};")
        self.write(self.editor, "Panel.h", "// struct Dummy { bool Initialize(); };")
        self.check(2)
        self.engine.rename(self.root / "missing")
        self.check(2)


if __name__ == "__main__":
    unittest.main()
