"""Original procedural stereo location sound for Inferno. Run python Rain.py Inferno.wav."""
import sys
import wave
from functools import lru_cache

import numpy as np
from scipy.signal import butter, sosfilt

RATE = 48000
RNG = np.random.default_rng(80860)
FRAME = np.arange(RATE * 48) / RATE
OUT = np.zeros((len(FRAME), 2))
# First ground contact from the GPU burn timeline and the hinged tree motion.
IMPACTS = (15.7425, 23.6049, 27.3456)


def ease(x):
    u = np.clip(x, 0, 1)
    return u*u*(3-2*u)


@lru_cache(maxsize=64)
def passband(low, high):
    return butter(3, [low, high], fs=RATE, btype="bandpass", output="sos")


def band(n, low, high):
    samples = sosfilt(passband(low, high), RNG.standard_normal(n))
    return samples / samples.std()


def drift(t, spacing, low, high):
    """Continuous random motion at a chosen time scale."""
    knots = np.arange(t[0], t[-1]+spacing, spacing)
    return np.interp(t, knots, RNG.uniform(low, high, len(knots)))


def eye(t):
    if t < 9:
        return -18+.94*t, 2.3+.24*t, -24+.74*t
    if t < 17:
        u = t-9
        return -3+.76*u, 1.3+.24*u, -12-.48*u
    if t < 25:
        u = t-17
        return 19+1.6*u, 21+.93*u, -24+1.22*u
    if t < 34:
        u = t-25
        return 6+1.48*u, 2.6+.26*u, -15-.34*u
    if t < 40:
        u = t-34
        return 39-u*1.1, 8+u*1.51, -22-u*.84
    u = t-40
    return -13+u*1.35, 1.6+.44*u, -9-u*.62


def scatter(start, signal, pan):
    # Equal-power pan and up to ~0.58 ms interaural delay. Keep moving
    # diffuse sounds phase coherent by varying only their level difference.
    offset = round(start*RATE)
    moving = np.ndim(pan) != 0
    for channel, side in enumerate((-1, 1)):
        i = offset if moving else offset-round(side*pan*14)
        # A leading ear may start before frame zero. Trim the source,
        # retaining the delay between ears instead of shifting the arrival.
        skip = max(0, -i)
        i = max(i, 0)
        n = min(len(signal)-skip, len(OUT)-i)
        if n > 0:
            position = pan[skip:skip+n] if moving else pan
            OUT[i:i+n, channel] += signal[skip:skip+n]*np.sqrt(1+side*position)


def burst(at, pan, low, high, attack, decay, gain):
    """Noise transient with a soft onset and an exponential tail (seconds)."""
    s = FRAME[:round((attack+6*decay)*RATE)]
    shape = ease(s/attack)*np.exp(-np.maximum(s-attack, 0)/decay)
    scatter(at, gain*shape*band(len(s), low, high), pan)


def forest():
    # Wind through the crowns. The branches move before the finer needles
    # flutter. Leave a pocket of quiet air just ahead of the first strike.
    t = FRAME
    swell = drift(t, 1.3, .48, 1.18)*drift(t, .31, .73, 1.23)
    swell *= 1-.58*ease((t-3.85)/1.05)*ease((6.5-t)/1.3)
    scatter(0, .076*swell*band(len(t), 75, 280), drift(t, 2.2, -.55, .55))
    for side in (-.84, .84):
        air = .062*band(len(t), 170, 670)+.021*band(len(t), 870, 3350)
        scatter(0, swell*air*drift(t, .14, .37, 1.34), side)
    for at, length, side in [(.23, 1.62, -.84), (1.48, 2.05, .72), (3.11, 1.44, -.49),
                             (40.18, 2.4, .58), (43.6, 2.72, -.8)]:
        s = FRAME[:round(length*RATE)]
        gust = ease(s/.43)*ease((length-s)/.73)*drift(s, .048, .33, 1.23)
        leaves = band(len(s), 560, 1770)+.61*band(len(s), 2100, 7200)
        scatter(at, .051*gust*leaves, side*(1-.7*s/length))
        for _ in range(54):
            j = RNG.integers(len(s))
            burst(at+s[j], side, 1450, 6700, .002, RNG.uniform(.006, .033), .059*gust[j])

    # Short, breathy bird calls in two parts of the canopy. The valley
    # reflection follows from the far side. No calls after the flash.
    for at, side, pitch, length in [(.74, -.58, 1780, .18), (.98, -.52, 2020, .094),
                                    (2.14, .73, 1310, .28), (2.55, .71, 1420, .14),
                                    (3.29, -.36, 1890, .13)]:
        s = FRAME[:round(length*RATE)]
        u = s/length
        f = pitch*(1+.28*np.sin(4.3*u)-.12*u+.024*np.sin(155*s))
        phase = 2*np.pi*np.cumsum(f)/RATE
        voice = np.sin(phase)+.14*np.sin(2.03*phase)+.18*band(len(s), 1400, 3800)
        voice *= .076*np.sin(np.pi*u)**1.4*drift(s, .013, .49, 1.1)
        scatter(at, voice, side)
        scatter(at+.106, .18*voice, -.74*side)


def strike_wave():
    # A compression followed by rarefaction. Each pulse has equal positive
    # and negative area. A fast shock rides on the slower pressure front.
    s = FRAME[:RATE]

    def pulse(width):
        x = s/width
        return x*(2-x)*np.exp(-x)

    front = 1.94*pulse(.00011)+1.62*pulse(.00073)+2.38*pulse(.0038)
    crack = 1.21*band(len(s), 640, 8650)*np.exp(-s/.023)
    crack += .96*band(len(s), 160, 1300)*np.exp(-s/.092)
    body = .94*band(len(s), 31, 119)*ease(s/.014)*np.exp(-s/.26)
    return (front+crack*ease(s/.0004)+body)*ease((1-s)/.08)


def propagate(signal, distance, bounces=0):
    # Approximate air and rock losses with a causal filter. Keep the
    # pressure pulse audible on speakers without spending headroom on DC.
    cutoff = 10300/(1+distance/75)/(1+.86*bounces)
    return sosfilt(passband(27, cutoff), signal)


def ridge_echoes(arrival, source, listener, right, wavefront, gain):
    # Four scattering sites on the valley rim. Follow broken paths between
    # the faces, measuring each return's excess path relative to the bolt.
    ridges = np.array([(-73, -7), (71, 19), (9, -82), (-20, 84)])
    x, z = ridges.T
    points = np.column_stack((x, ground(x, z), z))
    direct = np.linalg.norm(source-listener)
    for path in [(0, 1, 3, 2, 0), (1, 3, 0, 2), (2, 0, 1, 2, 3), (3, 2, 1, 0)]:
        previous = source
        length = 0
        for bounce, index in enumerate(path, 1):
            site = points[index]
            length += np.linalg.norm(previous-site)
            previous = site
            path_m = length+np.linalg.norm(site-listener)
            at = arrival+(path_m-direct)/343
            side = np.clip(np.dot(site-listener, right)/np.linalg.norm(site-listener), -.89, .89)
            level = gain*.34*.68**(bounce-1)*np.sqrt(125/path_m)
            scatter(at, level*propagate(wavefront, path_m, bounce), side)
            # Diffuse low end follows each discrete reflection.
            burst(at, side, 38, 98+175//bounce, .053*bounce, .31+.09*bounce, level*.72)


def thunder(arrival, pan, gain, source, listener, right):
    distance = np.linalg.norm(source-listener)
    # The near bolt has a return stroke at +170 ms in Flash(). The far
    # flash is a single, longer fork whose branches fan to screen left.
    if distance < 50:
        branches = [(0, 0, 1), (.008, -.14, .48), (.023, .32, .71),
                    (.049, -.38, .49), (.17, .02, .56), (.184, .17, .34)]
    else:
        branches = [(0, 0, 1), (.035, -.21, .63), (.081, -.49, .78), (.128, -.57, .45)]
    wavefront = np.zeros(round(1.2*RATE))
    for lag, offset, level in branches:
        stroke = level*strike_wave()
        start = round(lag*RATE)
        wavefront[start:start+len(stroke)] += stroke
        # The return stroke reuses the near channel. Only the extra
        # travel time along its branches contributes to air loss.
        extra = lag-.17 if lag >= .17 else lag
        filtered = propagate(stroke, distance+extra*343)
        scatter(arrival+lag, gain*filtered, np.clip(pan+offset, -.88, .88))
    ridge_echoes(arrival, source, listener, right, wavefront, gain)

    # Successively higher lengths of the channel arrive as a rolling
    # growl. Keep deep pressure close to centre while the upper band moves.
    s = FRAME[:10*RATE]
    roll = ease(s/.112)*np.exp(-s/(1.86+.008*distance))*ease((10-s)/1.2)
    roll *= drift(s, .33, .37, 1.22)*drift(s, .074, .65, 1.18)
    scatter(arrival, .72*gain*roll*band(len(s), 31, 95), pan*.3)
    side = np.interp(s, [0, .6, 1.5, 2.8, 4.7, 9], [pan, -.45, .57, -.43, .34, -.15])
    scatter(arrival, .37*gain*roll*band(len(s), 81, 245), side)


def timber(arrival, pan, height, gain, crown):
    # Match Forest.h's hinge duration. Stick-slip pulses excite the trunk
    # at uneven intervals. Splinters separate as the crown picks up speed.
    duration = .69*np.sqrt(height)
    start = arrival-duration
    s = FRAME[:round(duration*RATE)]
    u = s/duration
    stress = ease(u*5)*ease((1-u)*3.6)*drift(s, .17, .19, 1.28)
    slip = np.cumsum(drift(s, .11, 10, 34))/RATE
    pulse = (.5+.5*np.cos(2*np.pi*slip))**4
    phase = 2*np.pi*np.cumsum((152-56*u)*drift(s, .09, .89, 1.13))/RATE
    groan = .53*np.sin(phase)+.39*np.sin(2.37*phase)+band(len(s), 145, 465)
    scatter(start, gain*.38*groan*stress*(.32+pulse), pan)
    for _ in range(42):
        when = RNG.uniform(.1, .93)
        burst(start+duration*when, pan, 510, 3600, .0007, RNG.uniform(.006, .035),
              gain*(.1+.59*RNG.random()**3))
    scatter(start, gain*.29*band(len(s), 130, 890)*u**4, pan*(1-.38*u))

    # First contact, the crown crushing and scattered limbs settling.
    # The next two contacts follow abs(sin(10*t)) in the rebound animation.
    burst(arrival, pan, 340, 5100, .001, .051, 1.37*gain)
    # The hinge cracks at the base. The thud, bounce and loose limbs
    # radiate from the part of the tree which first touches the hillside.
    arrival, pan = crown
    burst(arrival, pan*.85, 38, 131, .008, .21, 1.46*gain)
    burst(arrival+.025, pan, 132, 620, .024, .14, .78*gain)
    for bounce in (1, 2):
        burst(arrival+bounce*np.pi/10, pan, 58, 285, .004, .095, gain*.44**bounce)
    for _ in range(53):
        lag = .019+1.44*RNG.random()**2
        side = np.clip(pan+RNG.uniform(-.43, .43), -.9, .9)
        level = gain*RNG.uniform(.16, .81)*np.exp(-lag*1.94)
        burst(arrival+lag, side, 260, 1340, .001, .031, level)
        burst(arrival+lag, side, 1520, 6400, .0005, .008, .64*level)


def ground(x, z):
    """Match Alpine::Ground for the hillside contacts and the valley rim."""
    ridge = ease((np.maximum(np.abs(x), np.abs(z))-38)/46)
    base = .48*np.sin(.19*x+.13*z)+.36*np.cos(.43*z-.09*x)+.11*np.sin(.62*x+.7*z)
    return base+ridge*(18+7*np.sin(x*.12+z*.06)+4*np.cos(z*.31+x*.25)+2*np.sin(x*.53+z*.29))


def contact(x, height):
    """Match Grove::Contact on the three featured sites inside the flat valley domain."""
    hinge = ground(x, 0)+.05*height
    east, north = np.cos(-.38), np.sin(-.38)
    limit = np.inf
    for f in np.arange(1, 17)/16:
        length = .95*height*f
        radius = height*(.022-.019*f)
        angle = np.pi/2
        for _ in range(3):
            r = length*np.sin(angle)
            y = ground(x+r*east, r*north)+radius
            angle = np.arccos(np.clip((y-hinge)/length, -1, 1))
        if angle < limit:
            limit = angle
            r = length*np.sin(angle)
            source = (x+r*east, hinge+length*np.cos(angle), r*north)
    return source


def event(t, xyz, thunderclap=False, gain=1, height=None):
    delta = np.array(xyz)-eye(t)
    distance = np.linalg.norm(delta)
    arrival = t+distance/343
    print(f"impact {t:.4f} arrives {arrival:.5f} s")
    # Camera targets at the five emissions, in the horizontal plane.
    if t < 9:
        target = (-10, 0)
    elif t < 17:
        target = (-10+(t-9)*1.22, 0)
    elif t < 25:
        target = (1+(t-17)*1.26, 2)
    elif t < 34:
        target = (10+(t-25)*1.44, 0)
    else:
        target = (24, 1)
    dx, dz = np.array(target)-np.array(eye(t))[[0, 2]]
    pan = np.clip((delta[0]*dz-delta[2]*dx)/(distance*np.hypot(dx, dz)), -.82, .82)
    if thunderclap:
        right = np.array([dz, 0, -dx])/np.hypot(dx, dz)
        thunder(arrival, pan, gain, np.array(xyz), np.array(eye(t)), right)
    else:
        hit = np.array(contact(xyz[0], height))-eye(t)
        distance = np.linalg.norm(hit)
        side = np.clip((hit[0]*dz-hit[2]*dx)/(distance*np.hypot(dx, dz)), -.82, .82)
        timber(arrival, pan, height, gain, (t+distance/343, side))


def fireline():
    t = FRAME[5*RATE:40*RATE]
    n = len(t)
    # The camera pulls above the canopy at 17 s, drops into the fire at
    # 25 s, then retreats as water reaches the burning fuel.
    near = np.interp(t, [5, 8.85, 9.2, 16.86, 17.13, 24.87, 25.14, 33.8, 34.22],
                     [.41, .54, 1, 1, .33, .39, 1, 1, .54])
    heat = ease((t-5)/5)*ease((39-t)/4.8)
    heat *= drift(t, 1.17, .61, 1.18)*drift(t, .18, .76, 1.24)
    billow = band(n, 45, 172)*(.56+.44*near)
    scatter(5, .264*heat*billow, drift(t, .92, -.5, .51))
    for side in (-.77, .77):
        flutter = drift(t, .042, .41, 1.38)*drift(t, .48, .44, 1.35)
        rush = .151*band(n, 148, 670)+near*.078*band(n, 690, 3500)
        scatter(5, rush*heat*flutter, side)
    # Turbulent tongues sweep past the listener and shed clusters of
    # sparks. Hollow pops are followed by much smaller, drier fragments.
    for _ in range(113):
        j = RNG.integers(n)
        at = t[j]
        side = RNG.uniform(-.87, .87)
        level = heat[j]*near[j]*RNG.uniform(.28, 1.31)
        s = FRAME[:RNG.integers(12000, 51000)]
        u = s/s[-1]
        flare = band(len(s), 93, 356)+.35*band(len(s), 420, 2180)
        scatter(at, .206*level*flare*ease(u*3)*ease((1-u)*1.45), side*(1-1.48*u))
        for _ in range(RNG.integers(9, 34)):
            lag = RNG.uniform(.008, .69)
            amp = level*(.072+.49*RNG.random()**3)
            pan = side*(1-1.37*lag)
            burst(at+lag, pan, 1070, 7400, .00037, RNG.uniform(.0014, .008), amp)
            if RNG.random() < .11:
                burst(at+lag, pan, 265, 1200, .0013, .021, amp*1.54)

    # A low flame moves across dry grass in the two ground-level shots.
    # Each tuft rustles, then fine stems snap in quick, uneven succession.
    for begin, end in [(9.2, 15.25), (25.1, 26.98), (28.3, 33.9)]:
        for at in RNG.uniform(begin, end-.35, round((end-begin)*3)):
            side = RNG.uniform(-.9, .33)
            length = RNG.uniform(.12, .34)
            s = FRAME[:round(length*RATE)]
            u = s/length
            level = RNG.uniform(.075, .154)*heat[round((at-5)*RATE)]
            hiss = band(len(s), 720, 4250)*ease(u*5)*ease((1-u)*1.5)
            scatter(at, level*hiss*drift(s, .013, .24, 1.3), side+.55*u)
            for lag in RNG.uniform(.012, length, RNG.integers(7, 17)):
                burst(at+lag, side+.55*lag/length, 1550, 7100, .00023, .0024, level*RNG.uniform(.5, 2.7))


def droplet(at, side, amp, surface):
    # A leaf flexes under the drop. The shorter, lower thwack of mud
    # leaves a spray of fine secondary impacts instead of ringing.
    if surface == "soil":
        burst(at, side, 210, 940, .0012, .009, .89*amp)
        burst(at+.0016, side, 870, 4200, .0007, .0043, .78*amp)
        return
    burst(at, side, 1700, 7900, .0005, .0034, amp)
    s = FRAME[:2800]
    if surface == "leaf":
        pitch = RNG.uniform(335, 970)
        phase = 2*np.pi*pitch*s*(1-2.7*s)
        tap = np.sin(phase)+.38*np.sin(1.65*phase)
        scatter(at, .82*amp*tap*ease(s/.0008)*np.exp(-s*115), side)
    else:
        # The cavity closes after the splash. A trapped bubble at ambient
        # pressure rings near 3.26 / radius (metres), then glides upward.
        radius = RNG.uniform(.0015, .0039)
        phase = 2*np.pi*(3.26/radius)*s*(1+3.1*s)
        bubble = np.sin(phase)*ease(s/.00065)*np.exp(-s*178)
        scatter(at+RNG.uniform(.003, .012), amp*bubble, side)


def downpour():
    t = FRAME[34*RATE:]
    n = len(t)
    rain = ease((t-34)/3)*(1-.64*ease((t-41)/7))
    close = ease((t-39.8)/.42)
    for side in (-.76, .76):
        gust = drift(t, .69, .58, 1.17)*drift(t, .084, .78, 1.19)
        wash = .097*band(n, 280, 1200)+.061*band(n, 1780, 7400)
        scatter(34, rain*gust*wash*(1-.38*close), side)
    # Dense splatter at the squall's peak gives way to distinct, local
    # contacts once the camera drops beneath the canopy again.
    for _ in range(2450):
        j = RNG.integers(n)
        side = RNG.uniform(-.94, .94)
        amp = rain[j]*RNG.uniform(.055, .243)*(.72+.36*close[j])
        droplet(t[j], side, amp, "leaf" if RNG.random() < .58 else "soil")
    for _ in range(47):
        at = RNG.uniform(37.45, 47.28)
        side = RNG.uniform(-.81, .81)
        level = RNG.uniform(.147, .35)*(.53+.47*ease((at-39.8)/.42))
        droplet(at, side, level, "puddle")
        if RNG.random() < .44:
            droplet(at+RNG.uniform(.048, .19), side, .6*level, "soil")
    # Runoff shaking free of low branches meets the floor below.
    for _ in range(25):
        at = RNG.uniform(40.09, 46.86)
        side = RNG.uniform(-.83, .83)
        droplet(at, side, .22, "leaf")
        fall = np.sqrt(2*RNG.uniform(.74, 1.95)/9.81)
        droplet(at+fall, side*.93, .265, "soil" if RNG.random() < .65 else "puddle")

    # Steam escapes in overlapping jets where the rain hits the front,
    # then only isolated hot spots persist under the wet canopy.
    for _ in range(80):
        at = RNG.triangular(34.94, 36.6, 39.8)
        side = RNG.uniform(-.84, .84)
        burst(at, side, 1310, 6800, RNG.uniform(.024, .19), RNG.uniform(.09, .43), RNG.uniform(.04, .138))
    for at, side in [(40.6, .58), (42.29, -.36), (44.13, -.69)]:
        burst(at, side, 810, 5700, .074, .43, .061)


def main(path):
    assert 5 < IMPACTS[0] < IMPACTS[1] < IMPACTS[2] < 39
    forest()
    fireline()
    downpour()
    event(5, (-10, 12, 0), True)
    event(34.5, (50, 20, 64), True, .56)
    for impact, x, height, gain in zip(IMPACTS, (-10, 3, 12), (12, 10.8, 12.6), (1, .74, 1.04)):
        event(impact, (x, 1, 0), height=height, gain=gain)

    fade = ease(FRAME/.38)*ease((FRAME[-1]-FRAME)/1.1)
    mix = np.tanh(OUT*.46)*fade[:, None]
    pcm = np.rint(26000*mix/np.max(np.abs(mix))).astype("<i2")
    with open(path, "xb") as file, wave.open(file, "wb") as wav:
        wav.setparams((2, 2, RATE, len(FRAME), "NONE", ""))
        wav.writeframes(pcm.tobytes())


if __name__ == "__main__":
    main(sys.argv[1])
