"""Создаёт копии сегментов дверей с заданным visportalmode в отдельной папке библиотеки.

Оригинальные сегменты не трогаются. Копии кладутся в Files\\segments\\BlackHelm\\ и
появляются в редакторе как отдельная группа. Кэш .bin/.dbo не копируется: редактор
прочитает профиль из .fps заново.

    python make_pm_segments.py            # создать копии (по умолчанию visportalmode=2)
    python make_pm_segments.py --remove   # удалить папку BlackHelm из библиотеки

visportalmode (FPSC-Universe.dba): 0 — авто (overlay -> tportalblocker=0),
N>0 — tportalblocker = N-1. Значит 2 -> 1 (стены сегмента режут BSP), 3 -> 2 («сплошной»).
"""
import argparse, os, re, shutil, sys

FILES = r"C:\Program Files (x86)\The Game Creators\FPS Creator\Files"
SEGROOT = os.path.join(FILES, "segments")
OUTDIR = os.path.join(SEGROOT, "BlackHelm")

# (исходный сегмент относительно segments\, имя копии, visportalmode)
COPIES = [
    (r"scifi\scenery\Door Armoury (auto).fps", "Door Armoury PM2 (auto).fps", 2),
    (r"scifi\scenery\Door Armoury (use).fps",  "Door Armoury PM2 (use).fps", 2),
    (r"scifi\scenery\Door Armoury (auto).fps", "Door Armoury PM3 (auto).fps", 3),
]


# PM2 copies of the door segments used by CloseContacts (Level1) -> segments/BlackHelm/CC/
CC_DIR = os.path.join(OUTDIR, "CC")
CC_DOORS = [
    "scifi/scenery/Door Armoury (auto).fps",
    "Scificom/Doors/Airlock door/Airlock_door2.fps",
    "ww2/scenery/Door Vault (use).fps",
    "OfficePack/Lift/Lift Doors A.fps",
    "sciencepack/classdoor3(use).fps",
    "Eckepack/breakabledoor/breakable wooden door.fps",
    "Modern Day/Doors/Door 2.fps",
    "Modern Day 2/Doors/Bathroom Door.fps",
    "Kasseyus/Space Derelict/Corridor 2/Doors and Windows/[NEW] C2D1.fps",
    "Kasseyus/Space Derelict/Corridor 2/Doors and Windows/[NEW] C2D1a.fps",
    "Kasseyus/Space Derelict/Corridor 3/Doors and Windows/[NEW] C3D2.fps",
    "scifi/scenery/Door Control Room (emboss).fps",
]


def patch_fps(text, mode):
    lines = text.splitlines()
    lines = [l for l in lines if not re.match(r"\s*visportalmode\s*=", l, re.I)]
    for i, l in enumerate(lines):
        if re.match(r"\s*visoverlay\s*=", l, re.I):
            lines.insert(i + 1, "visportalmode   = %d" % mode)
            break
    else:
        raise ValueError("no visoverlay line")
    return "\r\n".join(lines) + "\r\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--remove", action="store_true")
    ap.add_argument("--cc", action="store_true", help="PM2 copies of all CloseContacts door segments -> BlackHelm/CC")
    a = ap.parse_args()
    if a.cc and not a.remove:
        os.makedirs(CC_DIR, exist_ok=True)
        for src in CC_DOORS:
            sp = os.path.join(SEGROOT, src.replace("/", os.sep))
            dp = os.path.join(CC_DIR, os.path.basename(sp)[:-4] + " PM2.fps")
            text = open(sp, "r", encoding="latin-1").read()
            open(dp, "w", encoding="latin-1", newline="").write(patch_fps(text, 2))
            if os.path.exists(sp[:-4] + ".bmp"):
                shutil.copyfile(sp[:-4] + ".bmp", dp[:-4] + ".bmp")
            print("CC/%-40s <- %s" % (os.path.basename(dp), src))
        return
    if a.remove:
        if os.path.isdir(OUTDIR):
            shutil.rmtree(OUTDIR)
            print("removed", OUTDIR)
        return
    os.makedirs(OUTDIR, exist_ok=True)
    for src, dst, mode in COPIES:
        sp = os.path.join(SEGROOT, src)
        text = open(sp, "r", encoding="latin-1").read()
        dp = os.path.join(OUTDIR, dst)
        open(dp, "w", encoding="latin-1", newline="").write(patch_fps(text, mode))
        bmp = sp[:-4] + ".bmp"
        if os.path.exists(bmp):
            shutil.copyfile(bmp, dp[:-4] + ".bmp")
        print("%-32s <- %s  visportalmode=%d" % (dst, src, mode))


if __name__ == "__main__":
    sys.exit(main())
