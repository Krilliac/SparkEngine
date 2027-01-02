"""Stock layout. Positions and yaw in the same coordinate system as Skirmish.sparkscene."""

LENS = (0, 18.675, -9.85, 65.2, 0.0, 58.0)
# id, name, mesh, XYZ position, yaw, XYZ scale
ITEMS = [
    (0, "Ground", "court", (0, 0, 0), 0, (22, 0.1, 22)),
    (3, "Player", "kite", (0, 0, -4), 0, (2.5,) * 3),
    (4, "Enemy", "razor", (2.5, 0, 3.8), -162.23, (2.4,) * 3),
    (5, "Energy Pickup", "flux", (0, 0.1, 0), 0, (2.3,) * 3),
    (6, "Switchyard North Rail", "north", (0, 0, 10), 0, (20, 2, 0.5)),
    (7, "Switchyard East Rail", "west", (10, 0, 0), 90, (20, 2, 0.5)),
    (8, "Switchyard South Rail", "south", (0, 0, -10), 0, (20, 2, 0.5)),
    (9, "Switchyard West Rail", "west", (-10, 0, 0), 90, (20, 2, 0.5)),
    (10, "Switchyard Local", "express", (-12.776, 0, -1.2), 0, (1, 1, 1)),
    (11, "Switchyard Rapid", "express", (12.776, 0, 2.2), 180, (1, 1, 1)),
    (12, "Switchyard North West", "tower", (-10.57, 0, 11.36), 0, (1, 1, 1)),
    (13, "Switchyard North East", "tower", (10.57, 0, 11.36), 0, (1, 1, 1)),
    (14, "Switchyard South West", "tower", (-10.57, 0, -11.36), 0, (1, 1, 1)),
    (15, "Switchyard South East", "tower", (10.57, 0, -11.36), 0, (1, 1, 1)),
    (16, "Switchyard 09", "marquee", (0, 0, 10.73), 0, (1, 1, 1)),
    (17, "Switchyard Freight", "express", (15.979, 0, -4.3), 0, (1, 1, 1)),
    (18, "Switchyard West Baffle", "baffle", (-4.5, 0, 0.8), 90, (4.2, 1.2, 0.84)),
    (19, "Switchyard East Baffle", "baffle", (4.5, 0, -0.5), 90, (4.2, 1.2, 0.84)),
    (20, "Switchyard North Baffle", "baffle", (-1.2, 0, 6), 0, (3.6, 1.2, 0.84)),
    (21, "Switchyard South Baffle", "baffle", (1.5, 0, -6.4), 0, (3.6, 1.2, 0.84)),
]
TOUR = [
    (
        "Supply Cache",
        [-5.5939, 5.6284, -8.6274, 48, -18],
        [("Screen", "charger", -7.11, 0, -4.3, 15, 1.47), ("Cell", "flux", -7.11, 0.879, -4.3, 0, 2.63)],
    ),
    (
        "Sensor Station",
        [5.5939, 5.6284, -8.8274, 43.5, 18],
        [("Screen", "terminal", 7.13, 0, -3.42, 11, 1.35), ("Drone", "razor", 6.68, 0, -5.14, 195, 2.45)],
    ),
    (
        "Uplink Dais",
        [5.814, 5.9534, 3.004, 48, -18],
        [("Screen", "uplink", 4.408, 0, 7.42, -9, 1.15), ("Cell", "flux", 4.408, 0.427, 7.42, 8, 2.48)],
    ),
]
