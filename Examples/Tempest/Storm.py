"""Generate original stereo effects with python Storm.py Tempest.wav trace.csv."""
import sys
import wave
import numpy as np

rate = 48000
rng = np.random.default_rng(7044)
time = np.arange(50 * rate) / rate
trace = np.loadtxt(sys.argv[2], delimiter=",", skiprows=1)
if (trace.shape != (3000, 18) or not np.isfinite(trace).all() or
        not np.allclose(trace[:, 0], np.arange(3000) / 60, atol=1e-5)):
    raise ValueError("Expected a complete 50 s Tempest physics trace at 60 Hz")
impact, x, z, speed, release = trace[-1, 9:14]
mix = np.zeros((len(time), 2))
tau = 2 * np.pi


def noise(n, hz):
    count = max(3, int(n * hz / rate))
    return np.interp(np.arange(n), np.linspace(0, n - 1, count), rng.standard_normal(count))


def burst(start, duration, low, high, pan, attack, decay, metal=()):
    i = round(start * rate)
    t = time[i:i + round(duration * rate)] - start
    env = (1 - np.exp(-t / attack)) * np.exp(-t / decay)
    core = noise(len(t), 145) * low
    for freq in metal:
        core += .25 * np.sin(tau * freq * t) * np.exp(-t * 2)
    for channel in range(2):
        x = core + high * noise(len(t), 4900) + low * .32 * noise(len(t), 630)
        mix[i:i + len(t), channel] += env * x * (1 + (channel * 2 - 1) * pan)


gust = np.clip(.65 + .17 * noise(len(time), 1.25) + .23 * np.sin(time * .45), .2, 1.3)
motor = tau * (24 * time + .21 * np.sin(time * 2))
engine = .072 * np.sin(motor) + .044 * np.sin(motor * 3) + .027 * np.sin(motor * 5)
for ch in range(2):
    wind = .090 * noise(len(time), 490) + .048 * noise(len(time), 1900)
    rain = .030 * rng.standard_normal(len(time))
    howl = .021 * np.sin(tau * (419 * time + np.cumsum(gust * 47) / rate))
    mix[:, ch] = engine + gust * (wind + howl + rain)

# Thunder follows light. Stagger low-frequency reflections across the stereo field.
for onset, pan in [(8.7, -.38), (22.4, .4), (37.25, -.2), (44.7, .28)]:
    burst(onset, 4, .49, .095, pan, .014, .45)
    for j in range(6):
        burst(onset + .22 * j, 4, .14, .019, -pan, .25, .93)

for at in np.arange(.2, 49, 2.15):
    burst(at + rng.uniform(0, .8), 4, .115, .103, rng.uniform(-.6, .6), .43, 1.03)
# Behind the bridge glass, damp the outside wind and resolve rain on the pane.
window = np.clip(np.minimum(time - 18, 26 - time) * 6, 0, 1)
mix *= (1 - .53 * window[:, None])
for instant in rng.uniform(18.04, 25.98, 270):
    burst(instant, .064, .011, .058, rng.uniform(-.85, .85), .0006, .011)

if release >= 0:
    for delay in [0, .11, .38]:
        burst(release + delay, 2, .28, .25, .14, .001, .26, (89, 211, 343, 1038))
if impact >= 0:
    if not 0 <= release <= impact < 50 or speed <= 0:
        raise ValueError("Invalid impact record")
    level = np.clip(speed / 13, .32, 1.34)
    pan = np.clip((x - 20) / 22, -.55, .55)
    burst(impact, 4, .45 * level, .37 * level, pan, .021, .71)
    burst(impact + .012, 1.8, .19, .12, pan, .003, .18, (65, 109, 381))
    for dt in rng.uniform(.09, 1.8, 36):
        burst(impact + dt, .42, .05, .09, rng.uniform(-.72, .72), .004, .07)

# Water washing bow to stern follows measured deck inundation.
for channel, column in enumerate((16, 15)):
    wash = np.interp(time, trace[:, 0], trace[:, column])
    depth = np.interp(time, trace[:, 0], trace[:, 4])
    mix[:, channel] += (.32 * wash + .18 * depth) * (
        noise(len(time), 350) + .61 * noise(len(time), 4100))
burst(37, 10, .36, .22, .54, 3, 5)

fade = np.clip(np.minimum(time * 2, 50 - time), 0, 1)
samples = np.tanh(mix * .94) * fade[:, None] * .81
with wave.open(sys.argv[1], 'wb') as out:
    out.setparams((2, 2, rate, 0, 'NONE', 'NONE'))
    out.writeframes((32767 * samples).astype('<i2').tobytes())
