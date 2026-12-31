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

Each file is mono 48 kHz signed 16-bit PCM WAV for one-shot playback.
From the repository root, regenerate each kit with Python 3.12.

    python tools/audio/starter_foley.py --template PlatformerKit --output Templates/PlatformerKit/Assets/Audio/Showcase
    python tools/audio/starter_foley.py --template TopDownStarter --output Templates/TopDownStarter/Assets/Audio/Showcase
