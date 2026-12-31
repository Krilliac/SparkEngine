# SparkEngine technical showcase

## 01 Tempest / Active
50 seconds aboard a freighter in a night storm. Cold moonlight silhouettes the bow. Warm working lights give a sense of scale.

- [x] Audit WaterRenderer.cpp. The existing CPU Gerstner path provides displacement and height queries. Prototype a GPU surface with shared wave probes in Examples/Tempest.
- [ ] 0-12 s / Establish rolling swells, whitecaps, reflections and a bow wake from water level.
- [ ] 12-26 s / Track along weathered cargo and the bridge. Show lightning, volumetric clouds, wind-driven rain, wet decks and glass runoff.
- [ ] 26-35 s / Break lashings. Couple rigid freight to deck forces and sea contact. Synchronize steel impacts, spray and splashdown.
- [ ] 35-45 s / Engulf the ship with a rogue wave. Validate multi-point buoyancy in calm and storm conditions, deck wash and receding foam.
- [ ] 45-50 s / Reveal the aftermath. Mix spatial wind, rain, diesel, thunder, groaning steel and muffled water.
- [ ] Expose reusable ocean, wind and buoyancy controls in the editor. Add free camera, replay and benchmarks.

## Next demos in order
Difficulty estimates give graphics then physics out of five.

- [ ] 02 Verdant / 5/3 / Stream a procedural rainforest from sun to thunderstorm. Instance millions of leaves, animate branches and grass, light translucent foliage with GI and shafts. Add wildlife, insects, waterfalls, mist, wetness and growing puddles.
- [ ] 03 Neon Divide / 5/4 / Chase vehicles from wet cyberpunk streets to the skyline. Stress ray tracing, thousands of lights, holograms, animated signs, aerial and road traffic, crowds, volumetric steam, world streaming and GPU-driven rendering.
- [ ] 04 Sanctuary / 5/2 / Explore a modern home from day to night. Study marble, brushed metal, glass, leather, wood, windblown curtains and an infinity pool. Check indirect color bleed, soft shadows, reflections, exposure and interactive props.
- [ ] 05 Event Horizon / 5/4 / Approach a black hole past lensed stars and a turbulent accretion disk. Use compute, procedural space, custom distortion, HDR and large coordinates. Stretch asteroids, destroy the spacecraft and descend into darkness.
- [ ] 06 Avalanche / 4/5 / Follow vehicle tracks through deformable snow. Fracture an alpine ridge, uproot trees, bury cabins in powder and settle granular snow into persistent terrain. Profile volumetrics and large-scale destruction.
- [ ] 07 Ironclad / 5/5 / Wake a giant mech in a hangar. Animate hydraulics and gears with articulated physics, skeletons and IK. Deform terrain with footsteps, penetrate armor, expose machinery, fail components and rupture the reactor.
- [ ] 08 Inferno / 5/5 / Ignite trees with lightning. Propagate GPU fire by wind, moisture and fuel. Char and collapse trunks, spread embers, block sunlight with smoke and extinguish the forest with rain.
- [ ] 09 Abyss / 5/4 / Descend from caustics into a trench. Simulate underwater scattering, flocking fish, bioluminescence, vents and spatial acoustics. Reveal a procedurally animated giant and end with pressure failure.
- [ ] 10 Genesis / 5/5 / Fly from orbit through atmosphere and volumetric clouds over mountains, cities, forests and oceans. Land and walk without loading screens. Validate floating origins, procedural terrain, async streaming, virtualized geometry and dynamic LOD.

## Acceptance for every demo
- [ ] Audit first, implement missing DX12 Ultra features, document fallbacks and expose reusable systems in the editor. Use photoreal materials, detailed original or licensed assets with provenance, no placeholder geometry and original positional sound.
- [ ] Deliver a 45-90 second cinematic, interactive exploration where useful, 1080p60 master, mobile preview, inline GIF and versioned gallery. Consider 4K after profiling.
- [ ] Verify decoded frame progression, images and sound sync. Measure capture-off CPU/GPU time, VRAM and pacing separately. Compare matched DX11/DX12 where supported. Separate Ultra and native HDR evidence.

## Resume after a reset
On Main inspect git status in fin/work/se on ag/spark-dec27. Preserve edits and old captures. Check the latest checkpoint and continue the first unfinished task with one build owner. Record revision, paths, tests, limitations and next action before the usage ceiling. Keep commits local.

## Wave 44 / Tempest first cut
- [x] Render the freighter, rolling ocean, foam, wake, lightning and spray using Spark D3D12. Check the approach, cargo drop and breaker shots.
- [x] Add a 50-second original stereo soundscape. Correct upward rain, eliminate mixed exposures across cuts and keep submerged cargo from rising with the hull.
- [ ] Next implement force-based buoyancy and constrained cargo. Validate calm-water equilibrium and repeatable storm response. Emit spray and audio from actual first contact. Compare the 27-34 second shot against this version.
- [ ] Follow with deck wash, volumetric cloud lighting, glass runoff, positional audio, editor controls and capture-off profiling.

Source in Examples/Tempest. Reproduction instructions in README.md there. Outputs under fin/outputs/w44-tempest include proof3.png, full-inputs.csv, mux.py and qa.py. Reuse the 60 Hz frames in D:/CodexScratch/w44-full only for this exact render. The prototype uses scripted cargo and four sampled wave heights. Real-time Ultra, DX11 parity and HDR remain unverified.

## Wave 45 / Tempest Squall
- [x] Replace the scripted drop with integrated hull motion and a breakable lashing. Test displaced equilibrium, extreme sea states, repeatability, calm water and wind.
- [x] Drive spray, shell damage and stereo effects from measured contacts. The default tie-down fails at 27.400 s and the first corner hits water at 29.667 s at 14.03 m/s. In calm water without wind, the cargo stays secured.
- [x] Add volumetric clouds, refractive glass runoff, draining deck wash, free camera, pause, stepping, replay, capture-off timing and Cinematic Sequencer preset exchange.
- [ ] Verify a full manual editor-to-preview preset round trip and speaker playback. Extend camera-relative audio, test presented frame pacing and VRAM, then compare feature-matched backends. The current reduced model does not solve two-way fluid flow.

Resume in Examples/Tempest and see README.md for controls. The project builds separately against SparkEngine. Evidence lives under fin/outputs/w45-tempest. Use the verified videos and trace.csv for comparison. The earlier w45-full scratch images predate the pitch and wash corrections.

## Wave 46 / Tempest Undertow
- [x] Couple the vessel, cargo and deck reservoirs to a nonlinear local shallow-water grid. Preserve a one-way control and a separate hull-only test.
- [x] Use the camera basis for live sound, film export and a stationary 360 degree listener test. Include a close tracking shot from 31 seconds.
- [x] Compare replay, calm water and extreme controls. Check a single localized pulse propagating without further forcing, independent first-contact height, no early cargo response and reversed stereo channels.
- [ ] For future scale tests, measure physical device latency and VRAM, profile presentation pacing, compare DX11/DX12 and evaluate higher resolution near-field spray. Keep the depth-integrated model distinct from a 3D volume simulation.

The coupled run first contacted water at 29.592 s versus 29.667 s with feedback disabled. The offscreen benchmark averaged 2.424 ms per GPU draw at 1080p quality 4, excluding readback and presentation. Evidence is in fin/outputs/w46-tempest. See Examples/Tempest/README.md for reproduction. Preserve Squall and First Passage.
