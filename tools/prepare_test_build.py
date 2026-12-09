"""Превращает собранную редактором игру в тестовую копию с portalblock.

    python prepare_test_build.py <папка сборки> <имя теста>

<папка сборки> — папка, где лежат exe игры и Files\\ (результат Build Game).
Копия кладётся в C:\\BlackHelm\\test\\<имя теста>; исходная сборка не меняется.
В копии:
  - exe игры заменяется патченым v3.5 (build\\FPSC-Game_portalblock.exe), имя сохраняется;
  - рядом кладутся BlackHelm.dll и BlackHelm.ini (log=1, debugkey=1);
  - стоковые скрипты дверей (autodoor/dooruse/doorkey/doorremote), если они совпадают
    с оригиналами из test\\orig_scripts, заменяются версиями с portalblock.
"""
import filecmp, os, shutil, sys

ROOT = r"C:\BlackHelm"
PATCHED_EXE = os.path.join(ROOT, "build", "FPSC-Game_portalblock.exe")
DLL = os.path.join(ROOT, "src", "BlackHelm", "out", "BlackHelm.dll")
ORIG_SCRIPTS = os.path.join(ROOT, "test", "orig_scripts")
PB_SCRIPTS = os.path.join(ROOT, "test", "Level1", "Files", "scriptbank")
SCRIPTS = ["autodoor.fpi", "dooruse.fpi", "doorkey.fpi", "doorremote.fpi"]
INI = "[BlackHelm]\r\nlog=1\r\ndebugkey=1\r\n"


def find_game_exe(d):
    exes = [f for f in os.listdir(d) if f.lower().endswith(".exe")]
    # exe игры DBPro — самый большой (stub + оверлей с плагинами)
    exes.sort(key=lambda f: os.path.getsize(os.path.join(d, f)), reverse=True)
    if not exes:
        raise SystemExit("нет exe в " + d)
    return exes[0]


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    src, name = sys.argv[1], sys.argv[2]
    if not os.path.isdir(os.path.join(src, "Files")):
        raise SystemExit("в %s нет папки Files" % src)
    dst = os.path.join(ROOT, "test", name)
    if os.path.exists(dst):
        raise SystemExit("уже существует: %s (удалите или выберите другое имя)" % dst)
    exe = find_game_exe(src)
    print("копирую", src, "->", dst)
    shutil.copytree(src, dst)
    shutil.copyfile(os.path.join(dst, exe), os.path.join(dst, exe + ".orig"))
    shutil.copyfile(PATCHED_EXE, os.path.join(dst, exe))
    shutil.copyfile(DLL, os.path.join(dst, "BlackHelm.dll"))
    open(os.path.join(dst, "BlackHelm.ini"), "w", newline="").write(INI)
    print("exe:", exe, "-> патченый v3.5 (оригинал: %s.orig)" % exe)
    sb = os.path.join(dst, "Files", "scriptbank")
    for s in SCRIPTS:
        p = os.path.join(sb, s)
        if not os.path.exists(p):
            print("  %-15s нет в сборке" % s)
        elif filecmp.cmp(p, os.path.join(ORIG_SCRIPTS, s), shallow=False):
            shutil.copyfile(os.path.join(PB_SCRIPTS, s), p)
            print("  %-15s заменён версией с portalblock" % s)
        else:
            print("  %-15s ОТЛИЧАЕТСЯ от стокового — не трогаю, правьте вручную" % s)
    print("готово:", os.path.join(dst, exe))


if __name__ == "__main__":
    main()
