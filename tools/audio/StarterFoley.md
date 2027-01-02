# Starter template Foley

These original one-shots were synthesized locally for SparkEngine with
starter_foley.py using Python 3.12.10 and its standard library. All layers use
oscillators, seeded noise, filters and short delays. No samples, recordings,
music or external asset libraries were used.

| Template | File | Duration | Layers |
| --- | --- | --- | --- |
| PlatformerKit | jump.wav | 265 ms | Boot push, rising spring, wing rustle |
| PlatformerKit | land.wav | 295 ms | Paired heel hits, hollow deck, scuff |
| TopDownStarter | pulse.wav | 215 ms | Relay snap, electrical discharge, coil tail |
| TopDownStarter | impact.wav | 365 ms | Chassis thump, metal resonances, debris |
| RPGStarter | spell.wav | 465 ms | Blade sweep, enchanted edge, armour ringing |
| RPGStarter | harvest.wav | 1180 ms | Wood catch, arcing star, mantle bell |
| MMOStarter | portal.wav | 1480 ms | Lamp latch, air intake, Aether Gate release |
| MMOStarter | strike.wav | 320 ms | Mana arc, hollow bot hull, contact sparks |
| FPSStarter | shot.wav | 315 ms | Carbine report, breech, loading bay reflections |
| FPSStarter | reload.wav | 995 ms | Pack release, sliding rails, lock engaging |
| ThirdPersonStarter | leap.wav | 425 ms | Stone push-off, coat, silk pennant |
| ThirdPersonStarter | beacon.wav | 1360 ms | Iris mechanism, crystal resonances, wind |
| MultiplayerArena | blast.wav | 530 ms | Crossing arcs, ion burst, scattered sparks |
| MultiplayerArena | shield.wav | 895 ms | Field expansion, match-start shield lock |

Each file is mono 48 kHz signed 16-bit PCM WAV for one-shot playback.
From the repository root, regenerate each kit with Python 3.12.

    python tools/audio/starter_foley.py --template PlatformerKit --output Templates/PlatformerKit/Assets/Audio/Showcase
    python tools/audio/starter_foley.py --template TopDownStarter --output Templates/TopDownStarter/Assets/Audio/Showcase
    python tools/audio/starter_foley.py --template RPGStarter --output Templates/RPGStarter/Assets/Audio/Showcase
    python tools/audio/starter_foley.py --template MMOStarter --output Templates/MMOStarter/Assets/Audio/Showcase
    python tools/audio/starter_foley.py --template FPSStarter --output Templates/FPSStarter/Assets/Audio/Showcase
    python tools/audio/starter_foley.py --template ThirdPersonStarter --output Templates/ThirdPersonStarter/Assets/Audio/Showcase
    python tools/audio/starter_foley.py --template MultiplayerArena --output Templates/MultiplayerArena/Assets/Audio/Showcase
