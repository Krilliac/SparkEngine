"""Generate original stereo effects with python Storm.py Tempest.wav."""
import sys
import wave
import numpy as np

rate = 48000
rng = np.random.default_rng(7044)
time = np.arange(50 * rate) / rate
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
for at in [26.95, 27.38, 28.12]:
    burst(at, 2, .28, .25, .07, .001, .26, (89, 211, 343, 1038))
burst(29.68, 4, .47, .39, -.19, .045, .71)
burst(37, 10, .44, .27, .54, 3, 5)
for j in range(5):
    burst(39.1 + .62 * j, 6, .39, .26, .4 - j * .2, .16, 1.31)

fade = np.clip(np.minimum(time * 2, 50 - time), 0, 1)
samples = np.tanh(mix * .94) * fade[:, None] * .81
with wave.open(sys.argv[1], 'wb') as out:
    out.setparams((2, 2, rate, 0, 'NONE', 'NONE'))
    out.writeframes((32767 * samples).astype('<i2').tobytes())
