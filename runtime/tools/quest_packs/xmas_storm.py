"""The Christmas lobby's "make it snow" button, thicker and inside the room.

The button plays one effect twice for 13 seconds, at two actors. One of the two stood 9.2 m from the middle of a round
room of 7.5 m, and the effect's mist puffs were 15 m wide: 4 of 10 flakes and all of the mist were outside. Both actors
now stand in the middle, there are more, brighter and larger flakes that fall and swirl, and the mist puffs fit.

The effect and the two tables are laid out alike on PC and Quest. dev/xmtools uses this for the PC map.
"""
import struct

EFFECT = 0xEBE410D05B3D0D7B
SIZE = 2936
ROOM, RADIUS = (26.376, -2.186, 14.124), 7.53  # the inside of the room, fitted to its walls
# actor: (where it stood, where it stands now). A little apart, so that the two do not draw the same flakes.
SPOTS = {0xBF472D028C32254F: ((21.352, -1.355, 21.822), (26.676, -1.636, 14.124)),
         0x0005CC35B62ABF01: ((26.087, -2.495, 14.624), (26.076, -1.636, 14.124))}
# Of each of the two. The Quest has fewer flakes, a little larger.
FLAKES = {"pc": (2400, 0.13), "quest": (1400, 0.16)}
FLAKE_LIFE, FLAKE_REACH, FALL, SWIRL, BRIGHT = 4.0, 5.2, -1.0, 0.3, 1.0
MIST, MIST_LIFE, MIST_REACH, MIST_WIDE, MIST_ALPHA = 120, (1.0, 2.0), 4.4, 4.2, 0.085

FLAKE_SYSTEM, MIST_SYSTEM = 0x350, 0x350 + 0x1C8  # u32 most particles, f32 life from, f32 life to
FLAKE_EMITTER, MIST_EMITTER = 1512, 2168          # f32 +0x2c/+0x30 a second, +0x70/74/78 radius
FLAKE_PARAMS, MIST_PARAMS = 1352, 1936            # half floats


class StormError(ValueError):
    pass


def effect(raw, kind):
    """The effect's bytes with the new storm; kind: "pc" or "quest"."""
    b = bytearray(raw)

    def swap(fmt, at, was, now):
        have = struct.unpack_from(fmt, b, at)
        if any(abs(h - w) > 1e-3 * max(1, abs(w)) for h, w in zip(have, was, strict=True)):
            raise StormError(f"the storm effect is not the known one: {have} at {at}")
        struct.pack_into(fmt, b, at, *now)

    if len(b) != SIZE:
        raise StormError("the storm effect is not the known one")
    most, wide = FLAKES[kind]
    swap("<I2f", FLAKE_SYSTEM, (600, 3, 3), (most, FLAKE_LIFE, FLAKE_LIFE))
    swap("<2f", FLAKE_EMITTER + 0x2C, (200, 200), (most / FLAKE_LIFE,) * 2)
    swap("<3f", FLAKE_EMITTER + 0x70, (5, 5, 5), (FLAKE_REACH,) * 3)
    p = FLAKE_PARAMS
    swap("<3e", p + 16, (0, 0, 0), (0, FALL, 0))
    swap("<3e", p + 24, (0.3, 0.1, 0.1), (BRIGHT, wide, wide))
    swap("<3e", p + 34, (0.1, 0.1, 0.1), (SWIRL,) * 3)
    swap("<e", p + 70, (0.3,), (BRIGHT,))
    swap("<2e", p + 114, (0.1, 0.1), (wide, wide))
    swap("<I2f", MIST_SYSTEM, (500, 1, 2), (MIST, *MIST_LIFE))
    swap("<2f", MIST_EMITTER + 0x2C, (20, 20), (MIST / MIST_LIFE[1],) * 2)
    swap("<3f", MIST_EMITTER + 0x70, (5, 5, 5), (MIST_REACH,) * 3)
    p = MIST_PARAMS
    swap("<e", p + 100, (0.0593,), (MIST_ALPHA,))
    swap("<e", p + 206, (5,), (MIST_WIDE / 3,))  # times the 3 m at +42
    return bytes(b)


def moved(actors, transforms):
    """(CActorDataResource, CTransformCR) with the two actors in the middle of the room."""
    a, t = bytearray(actors), bytearray(transforms)
    _, size, _, _, _, _, count, _ = struct.unpack_from("<QQQIIQQQ", t, 0)
    step = size // count
    rows = {}
    for i in range(count):
        at = 56 + step * i
        rows.setdefault(struct.unpack_from("<Q", t, at + 8)[0], []).append(at + 48)
    for e, (was, now) in SPOTS.items():
        if not rows.get(e):
            raise StormError(f"{e:016x} is not in the lobby")
        old = bytes(t[rows[e][0]:rows[e][0] + 12])
        if any(abs(x - y) > 2e-3 for x, y in zip(struct.unpack("<3f", old), was)) or a.count(old) != 1:
            raise StormError(f"{e:016x} does not stand where it did")
        new = struct.pack("<3f", *now)
        for at in rows[e]:  # the actor and the parts that hang on it
            if t[at:at + 12] != old:
                raise StormError(f"a part of {e:016x} stands elsewhere")
            t[at:at + 12] = new
        at = a.index(old)
        a[at:at + 12] = new
    return bytes(a), bytes(t)
