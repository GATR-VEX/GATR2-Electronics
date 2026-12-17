# universal_uf2.py
# One UF2 for either board: the Pico (RP2040) build followed by the Pico 2
# (RP2350) build. Each boot ROM writes only the blocks tagged with its own
# family ID and skips the rest, so the file flashes on both.
# Runs after each env's link; writes .pio/build/locaGATR.uf2 once both exist.

from os.path import getmtime, isfile, join

Import("env")

RP2040_ENV = "control_board_v1"
RP2350_ENV = "control_board_v1_pico2"

UF2_BLOCK_SIZE = 512


def build_uf2(env_name):
    return join(env.subst("$PROJECT_BUILD_DIR"), env_name, "firmware.uf2")


def write_universal(target, source, env):
    parts = [build_uf2(RP2040_ENV), build_uf2(RP2350_ENV)]
    missing = [p for p in parts if not isfile(p)]
    if missing:
        print("locaGATR.uf2 not written, build both envs: pio run -e %s -e %s" % (RP2040_ENV, RP2350_ENV))
        return

    out = join(env.subst("$PROJECT_BUILD_DIR"), "locaGATR.uf2")
    data = b"".join(open(p, "rb").read() for p in parts)
    if len(data) % UF2_BLOCK_SIZE != 0:
        print("locaGATR.uf2 not written: a part is not a whole number of UF2 blocks")
        return

    with open(out, "wb") as f:
        f.write(data)

    # Older part: the other env was not rebuilt this time.
    age = abs(getmtime(parts[0]) - getmtime(parts[1]))
    note = "  (parts built %.0f s apart)" % age if age > 60 else ""
    print("Wrote %s, Pico + Pico 2%s" % (out, note))


env.AddPostAction("$BUILD_DIR/${PROGNAME}.elf", write_universal)
