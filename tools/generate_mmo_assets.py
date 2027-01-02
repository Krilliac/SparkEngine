#!/usr/bin/env python3
"""
Generate legacy texture/audio assets and verify authored models for SparkGameMMO.

Creates legacy procedurally generated textures and audio for the MMO module.
Those outputs retain their existing CC0 attribution. Blender-authored models
use the repository Spark Open License 1.0 and are validated, never overwritten.

Usage:
    python3 tools/generate_mmo_assets.py
"""

import math
import os
import json

from generate_default_assets import (
    _make_png, make_solid, normal_map, surface, make_wav_ambient, make_wav_impact,
    make_wav_music_loop, make_wav_sine, make_wav_sweep, pcm, smooth,
)

ASSET_ROOT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "Assets")


def make_noise_color(w, h, base_color, variation=30, seed=42):
    """Noisy texture based on a base color for natural-looking surfaces."""
    state = seed
    pixels = []
    for _ in range(w * h):
        state = (state * 1103515245 + 12345) & 0x7FFFFFFF
        v = ((state >> 16) & 0xFF) / 255.0
        offset = int((v - 0.5) * 2 * variation)
        r = max(0, min(255, base_color[0] + offset))
        g = max(0, min(255, base_color[1] + offset))
        b = max(0, min(255, base_color[2] + offset))
        pixels.append((r, g, b, 255))
    return _make_png(w, h, pixels)


def make_gradient_radial(w, h, center_color, edge_color):
    """Radial gradient from center to edges."""
    cx, cy = w / 2, h / 2
    max_dist = math.sqrt(cx * cx + cy * cy)
    pixels = []
    for y in range(h):
        for x in range(w):
            dx, dy = x - cx, y - cy
            t = min(1.0, math.sqrt(dx * dx + dy * dy) / max_dist)
            r = int(center_color[0] * (1 - t) + edge_color[0] * t)
            g = int(center_color[1] * (1 - t) + edge_color[1] * t)
            b = int(center_color[2] * (1 - t) + edge_color[2] * t)
            pixels.append((r, g, b, 255))
    return _make_png(w, h, pixels)


# ---------------------------------------------------------------------------
# WAV writer
# ---------------------------------------------------------------------------

def make_wav_fanfare(duration_s=2.0, sample_rate=22050, root=261.63):
    """Stagger four bell attacks and carry their decays underneath the cadence."""
    signal = [0.] * round(duration_s * sample_rate)
    for j, ratio in enumerate((1, 1.5, 1.25, 2)):
        start = round(j * .145 * len(signal))
        for i in range(len(signal) - start):
            phase = math.tau * root * ratio * i / sample_rate
            env = smooth(i / 190) * math.exp(-4.5 * i / len(signal))
            signal[start + i] += env * (math.sin(phase) + .24 * math.sin(phase * 2.01)
                                       + .19 * math.sin(phase * .5))
    return pcm(signal, sample_rate, .63)


# ---------------------------------------------------------------------------
# File writer
# ---------------------------------------------------------------------------

def write_file(rel_path: str, data) -> None:
    full = os.path.join(ASSET_ROOT, rel_path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    mode = "wb" if isinstance(data, bytes) else "w"
    with open(full, mode) as f:
        f.write(data)
    size_kb = len(data) / 1024 if isinstance(data, bytes) else len(data.encode()) / 1024
    print(f"  {rel_path:55s}  ({size_kb:.1f} KB)")


# ---------------------------------------------------------------------------
# MMO Textures
# ---------------------------------------------------------------------------

def generate_mmo_textures():
    print("\n=== MMO Textures ===")

    for kind, seed, strength in (("cobblestone", 93, 2.7), ("stone", 101, 2.1),
                                 ("dungeon_stone", 150, 2.5), ("foliage", 202, 0),
                                 ("fabric", 303, 0), ("npc_guard", 404, 0)):
        diffuse, relief = surface(kind, seed)
        write_file(f"Textures/MMO/{kind}_diffuse.png", diffuse)
        if strength:
            write_file(f"Textures/MMO/{kind}_normal.png", normal_map(256, relief, strength))

    for kind, seed in (("grass", 505), ("rock", 606), ("sand", 707)):
        write_file(f"Textures/Terrain/{kind}_diffuse.png", surface(kind, seed)[0])

    # UI textures
    write_file("Textures/MMO/UI/panel_bg.png",
               make_solid(64, 64, (20, 22, 28, 220)))
    write_file("Textures/MMO/UI/panel_border.png",
               make_solid(4, 4, (100, 85, 55, 255)))
    write_file("Textures/MMO/UI/button_normal.png",
               make_noise_color(32, 16, (60, 55, 45), variation=5, seed=801))
    write_file("Textures/MMO/UI/button_hover.png",
               make_noise_color(32, 16, (80, 70, 50), variation=5, seed=802))
    write_file("Textures/MMO/UI/button_pressed.png",
               make_noise_color(32, 16, (45, 40, 35), variation=5, seed=803))
    write_file("Textures/MMO/UI/health_bar.png",
               make_solid(64, 8, (180, 40, 40, 255)))
    write_file("Textures/MMO/UI/mana_bar.png",
               make_solid(64, 8, (40, 80, 200, 255)))
    write_file("Textures/MMO/UI/xp_bar.png",
               make_solid(64, 8, (160, 140, 40, 255)))
    write_file("Textures/MMO/UI/stamina_bar.png",
               make_solid(64, 8, (60, 170, 60, 255)))
    write_file("Textures/MMO/UI/bar_bg.png",
               make_solid(64, 8, (20, 20, 20, 200)))
    write_file("Textures/MMO/UI/minimap_frame.png",
               make_gradient_radial(64, 64, (40, 45, 55), (15, 15, 20)))
    write_file("Textures/MMO/UI/tooltip_bg.png",
               make_solid(4, 4, (15, 15, 20, 240)))

    # Item rarity border colors
    write_file("Textures/MMO/UI/rarity_common.png",
               make_solid(4, 4, (160, 160, 160, 255)))
    write_file("Textures/MMO/UI/rarity_uncommon.png",
               make_solid(4, 4, (30, 180, 30, 255)))
    write_file("Textures/MMO/UI/rarity_rare.png",
               make_solid(4, 4, (30, 100, 255, 255)))
    write_file("Textures/MMO/UI/rarity_epic.png",
               make_solid(4, 4, (160, 50, 220, 255)))
    write_file("Textures/MMO/UI/rarity_legendary.png",
               make_solid(4, 4, (255, 165, 0, 255)))

    # Class/race icons (simple colored squares for now)
    class_colors = {
        "warrior": (180, 50, 50), "ranger": (50, 150, 50), "mage": (80, 80, 220),
        "healer": (220, 220, 80), "engineer": (180, 120, 50)
    }
    for name, color in class_colors.items():
        write_file(f"Textures/MMO/UI/icon_{name}.png",
                   make_gradient_radial(32, 32, color, (color[0] // 3, color[1] // 3, color[2] // 3)))

    race_colors = {
        "human": (200, 180, 160), "elf": (140, 200, 160), "dwarf": (180, 150, 100), "orc": (120, 160, 100)
    }
    for name, color in race_colors.items():
        write_file(f"Textures/MMO/UI/icon_{name}.png",
                   make_gradient_radial(32, 32, color, (color[0] // 3, color[1] // 3, color[2] // 3)))

    # Chat channel icons
    channel_colors = {
        "chat_area": (200, 200, 200), "chat_global": (255, 200, 50),
        "chat_party": (100, 150, 255), "chat_whisper": (220, 100, 220)
    }
    for name, color in channel_colors.items():
        write_file(f"Textures/MMO/UI/{name}.png",
                   make_solid(16, 16, (*color, 255)))


# ---------------------------------------------------------------------------
# MMO Audio
# ---------------------------------------------------------------------------

def generate_mmo_audio():
    print("\n=== MMO Audio ===")

    # Circular ambience with a different resonant space for each zone.
    write_file("Audio/MMO/ambient_town.wav",
               make_wav_ambient(3.0, base_freq=120, harmonics=3, amplitude=0.08, seed=100))
    write_file("Audio/MMO/ambient_wilderness.wav",
               make_wav_ambient(3.0, base_freq=60, harmonics=5, amplitude=0.12, seed=200))
    write_file("Audio/MMO/ambient_dungeon.wav",
               make_wav_ambient(3.0, base_freq=40, harmonics=6, amplitude=0.1, seed=300))
    write_file("Audio/MMO/ambient_arena.wav",
               make_wav_ambient(3.0, base_freq=100, harmonics=2, amplitude=0.06, seed=400))

    for zone, chord, bpm in (("town", (196, 247, 294), 92), ("combat", (165, 196, 247), 132),
                             ("dungeon", (110, 165, 208), 68), ("boss", (82, 123, 175), 148)):
        write_file(f"Audio/MMO/music_{zone}.wav", make_wav_music_loop(chord, bpm))
    write_file("Audio/MMO/music_victory.wav", make_wav_fanfare(2.0))

    # UI sounds
    write_file("Audio/MMO/ui_login.wav",
               make_wav_fanfare(1.0))
    write_file("Audio/MMO/ui_error.wav",
               make_wav_sweep(0.3, 400, 200, amplitude=0.4))
    write_file("Audio/MMO/ui_success.wav",
               make_wav_sine(0.2, 880, amplitude=0.3))
    write_file("Audio/MMO/ui_levelup.wav",
               make_wav_fanfare(1.5))
    write_file("Audio/MMO/ui_achievement.wav",
               make_wav_fanfare(1.0, root=349.23))
    write_file("Audio/MMO/ui_chat_msg.wav",
               make_wav_sine(0.05, 600, amplitude=0.15))
    write_file("Audio/MMO/ui_inventory_open.wav",
               make_wav_sine(0.1, 500, amplitude=0.2))
    write_file("Audio/MMO/ui_equip.wav",
               make_wav_impact(.15, hz=483, grit=.42))
    write_file("Audio/MMO/ui_craft_start.wav",
               make_wav_sweep(0.3, 300, 600, amplitude=0.3))
    write_file("Audio/MMO/ui_craft_complete.wav",
               make_wav_sine(0.3, 660, amplitude=0.3))
    write_file("Audio/MMO/ui_trade_complete.wav",
               make_wav_sine(0.25, 523, amplitude=0.25))
    write_file("Audio/MMO/ui_quest_complete.wav",
               make_wav_fanfare(1.2))

    # Combat sounds
    write_file("Audio/MMO/combat_sword_hit.wav",
               make_wav_impact(.26, hz=932, grit=.37, echo=.032))
    write_file("Audio/MMO/combat_magic_cast.wav",
               make_wav_sweep(0.4, 200, 800, amplitude=0.35))
    write_file("Audio/MMO/combat_heal.wav",
               make_wav_sweep(0.5, 400, 800, amplitude=0.25))
    write_file("Audio/MMO/combat_block.wav",
               make_wav_impact(.19, hz=295, grit=.53))
    write_file("Audio/MMO/combat_crit.wav",
               make_wav_sweep(0.2, 1000, 300, amplitude=0.5))
    write_file("Audio/MMO/combat_death.wav",
               make_wav_sweep(0.8, 400, 40, amplitude=0.4))
    write_file("Audio/MMO/combat_respawn.wav",
               make_wav_sweep(0.6, 200, 500, amplitude=0.3))

    # World boss
    write_file("Audio/MMO/boss_roar.wav",
               make_wav_sweep(1.0, 80, 40, amplitude=0.6))
    write_file("Audio/MMO/boss_ability_warn.wav",
               make_wav_sine(0.5, 440, amplitude=0.4))
    write_file("Audio/MMO/boss_phase_change.wav",
               make_wav_sweep(1.5, 100, 300, amplitude=0.5))
    write_file("Audio/MMO/boss_defeated.wav",
               make_wav_fanfare(2.0, root=196.0))


# ---------------------------------------------------------------------------
# MMO Models (preserved Blender exports)
# ---------------------------------------------------------------------------

def generate_mmo_models():
    """Preserve authored exports; never replace them with procedural placeholders."""
    from pathlib import Path
    from blender.validate_mmo_props import validate_exports

    print("\n=== Verify Blender MMO Models ===")
    validate_exports(Path(ASSET_ROOT).resolve().parent)
    print("  Preserving all 16 Blender-authored models. Regenerate with tools/blender/author_mmo_props.py.")


# ---------------------------------------------------------------------------
# Asset manifest
# ---------------------------------------------------------------------------

def generate_asset_manifest():
    print("\n=== Asset Manifest ===")

    from blender.validate_mmo_props import NAMES as model_names

    manifest = {
        "name": "SparkGameMMO Assets",
        "version": "1.0.0",
        "description": "Blender-authored models with tileable surfaces and synthesized audio for SparkGameMMO",
        "license": "Mixed: models use Spark Open License 1.0; legacy textures/audio retain CC0",
        "model_generator": "tools/blender/author_mmo_props.py",
        "model_provenance": "Art/Blender/MMO/provenance.json",
        "generator": "tools/generate_mmo_assets.py",
        "recommended_replacements": {
            "models": [
                {"source": "Kenney.nl", "url": "https://kenney.nl/assets", "license": "CC0",
                 "packs": ["Fantasy Town Kit", "Nature Kit", "Dungeon Pack"]},
                {"source": "Quaternius", "url": "https://quaternius.com/packs/", "license": "CC0",
                 "packs": ["Ultimate Fantasy Pack", "Ultimate Modular Dungeon"]},
                {"source": "Kay Lousberg", "url": "https://kaylousberg.com/game-assets", "license": "CC0",
                 "packs": ["Fantasy Characters", "Dungeon Assets"]}
            ],
            "textures": [
                {"source": "ambientCG", "url": "https://ambientcg.com/", "license": "CC0",
                 "note": "PBR materials: ground, stone, metal, wood, fabric"},
                {"source": "Polyhaven Textures", "url": "https://polyhaven.com/textures", "license": "CC0",
                 "note": "High-quality PBR texture sets"},
                {"source": "Kenney.nl", "url": "https://kenney.nl/assets/category:Textures", "license": "CC0",
                 "note": "Pixel-art and stylized texture packs"}
            ],
            "audio": [
                {"source": "Kenney.nl", "url": "https://kenney.nl/assets/category:Audio", "license": "CC0",
                 "packs": ["RPG Audio", "UI Audio", "Impact Sounds"]},
                {"source": "Freesound.org", "url": "https://freesound.org/", "license": "CC0 (filter)",
                 "note": "Filter by CC0 license for royalty-free sounds"},
                {"source": "OpenGameArt.org", "url": "https://opengameart.org/art-search-advanced?keys=&field_art_type_tid%5B%5D=13", "license": "Various CC",
                 "note": "RPG/Fantasy sound effects and music"}
            ],
            "fonts": [
                {"source": "Google Fonts", "url": "https://fonts.google.com/", "license": "OFL/Apache",
                 "note": "Cinzel for fantasy headings, Roboto for UI"},
                {"source": "Font Squirrel", "url": "https://www.fontsquirrel.com/", "license": "Various",
                 "note": "Many free commercial-use fonts"}
            ]
        },
        "categories": {
            "textures": {
                "environment": [
                    "Textures/MMO/cobblestone_diffuse.png",
                    "Textures/MMO/stone_diffuse.png",
                    "Textures/MMO/dungeon_stone_diffuse.png",
                    "Textures/MMO/foliage_diffuse.png",
                    "Textures/MMO/fabric_diffuse.png",
                    "Textures/MMO/npc_guard_diffuse.png",
                    "Textures/MMO/stone_normal.png",
                    "Textures/MMO/cobblestone_normal.png",
                    "Textures/MMO/dungeon_stone_normal.png"
                ],
                "ui": [
                    "Textures/MMO/UI/panel_bg.png",
                    "Textures/MMO/UI/health_bar.png",
                    "Textures/MMO/UI/mana_bar.png",
                    "Textures/MMO/UI/xp_bar.png"
                ],
                "icons": [
                    "Textures/MMO/UI/icon_warrior.png",
                    "Textures/MMO/UI/icon_ranger.png",
                    "Textures/MMO/UI/icon_mage.png",
                    "Textures/MMO/UI/icon_healer.png",
                    "Textures/MMO/UI/icon_engineer.png"
                ]
            },
            "audio": {
                "ambient": [
                    "Audio/MMO/ambient_town.wav",
                    "Audio/MMO/ambient_wilderness.wav",
                    "Audio/MMO/ambient_dungeon.wav",
                    "Audio/MMO/ambient_arena.wav"
                ],
                "music": [
                    "Audio/MMO/music_town.wav",
                    "Audio/MMO/music_combat.wav",
                    "Audio/MMO/music_dungeon.wav",
                    "Audio/MMO/music_boss.wav"
                ],
                "ui": [
                    "Audio/MMO/ui_login.wav",
                    "Audio/MMO/ui_levelup.wav",
                    "Audio/MMO/ui_achievement.wav",
                    "Audio/MMO/ui_craft_complete.wav"
                ],
                "combat": [
                    "Audio/MMO/combat_sword_hit.wav",
                    "Audio/MMO/combat_magic_cast.wav",
                    "Audio/MMO/combat_heal.wav",
                    "Audio/MMO/combat_crit.wav"
                ]
            },
            "models": [f"Models/MMO/{name}.obj" for name in model_names],
            "scenes": [
                "Scenes/MMO/town_square.scene",
                "Scenes/MMO/wilderness.scene",
                "Scenes/MMO/shadow_crypt.scene",
                "Scenes/MMO/battleground.scene"
            ]
        }
    }

    write_file("MMO/asset_manifest.json", json.dumps(manifest, indent=2).encode())


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main():
    print(f"Generating MMO assets in: {ASSET_ROOT}")

    # Fail before any writes if authored models are missing or invalid.
    generate_mmo_models()
    generate_mmo_textures()
    generate_mmo_audio()
    generate_asset_manifest()

    print(f"\nDone! MMO legacy texture/audio assets generated; Blender models preserved in {ASSET_ROOT}/")
    print("\nSee Assets/MMO/asset_manifest.json for per-category attribution and model provenance")
    print("and Art/Blender/README.md for the ongoing asset quality pass.\n")


if __name__ == "__main__":
    main()
